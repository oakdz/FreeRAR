// FreeRAR core — native .fr archive format (FreeRAR LZ compression)
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Container: 32-byte header ("FREERAR\x01"), per-entry block streams (256 KiB
// blocks, each stored raw or compressed with FR-LZ), then a table of contents
// ("FRTOC\0\0\0") with names, types, modes, mtimes, sizes, offsets and CRC32.
//
// FR-LZ: LZ77 (32 KiB window, min match 3, max match 258, hash chains + lazy
// greedy) token stream entropy-coded with per-block canonical Huffman codes:
// one alphabet for literals + length buckets (286 symbols incl. EOB) and one
// for distance buckets (30 symbols), with deflate-style extra bits. Blocks
// that do not shrink are stored raw (method 0), so incompressible data never
// grows by more than the 9-byte block header.

use std::cmp::Reverse;
use std::collections::BinaryHeap;
use std::fs::{self, File, OpenOptions};
use std::io::{Cursor, Read, Seek, SeekFrom, Write};
use std::path::Path;
use std::time::{SystemTime, UNIX_EPOCH};

use crc32fast::Hasher as Crc32;

use crate::entry::Entry;
use crate::error::{FreerarError, Result};
use crate::options::{CreateItem, CreateOptions, CreateSource, ListResult, ResultInfo};
use crate::progress::{OpContext, Progress};

pub const MAGIC: &[u8; 8] = b"FREERAR\x01";
const TOC_MAGIC: &[u8; 8] = b"FRTOC\x00\x00\x00";
const HEADER_SIZE: u64 = 32;

const BLOCK_RAW_MAX: usize = 256 * 1024;
/// FR-X block size = dictionary/window size, scaled by level (4-16 MiB).
const FRX_BLOCK_MIN: usize = 4 * 1024 * 1024;
const MAX_DECODE_BLOCK: usize = 20 * 1024 * 1024;

fn frx_block_size(level: i32) -> usize {
    match level {
        7 | 8 => 8 * 1024 * 1024,
        9.. => 16 * 1024 * 1024,
        _ => FRX_BLOCK_MIN,
    }
}
const WINDOW: usize = 32_768;
const MIN_MATCH: usize = 3;
const MAX_MATCH: usize = 258;

const LITLEN_SYMS: usize = 286;
const DIST_SYMS: usize = 30;
const EOB_SYMBOL: usize = 285;
const BLOCK_TEMPLATE_LEN: usize = LITLEN_SYMS + DIST_SYMS; // 316

const LEN_BASE: [u16; 29] = [
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131,
    163, 195, 227, 258,
];
const LEN_EXTRA: [u8; 29] = [
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0,
];
const DIST_BASE: [u16; 30] = [
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537,
    2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577,
];
const DIST_EXTRA: [u8; 30] = [
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13,
    13,
];

// ---- bit helpers -----------------------------------------------------------

struct BitWriter {
    out: Vec<u8>,
    acc: u64,
    nbits: u8,
}

impl BitWriter {
    fn new() -> Self {
        Self { out: Vec::new(), acc: 0, nbits: 0 }
    }
    fn write_bits(&mut self, value: u64, bits: u8) {
        if bits == 0 {
            return;
        }
        let mask = if bits >= 64 { u64::MAX } else { (1u64 << bits) - 1 };
        self.acc = (self.acc << bits) | (value & mask);
        self.nbits += bits;
        while self.nbits >= 8 {
            self.nbits -= 8;
            self.out.push((self.acc >> self.nbits) as u8);
            if self.nbits == 0 {
                self.acc = 0;
            } else {
                self.acc &= (1u64 << self.nbits) - 1;
            }
        }
    }
    fn finish(mut self) -> Vec<u8> {
        if self.nbits > 0 {
            let byte = (self.acc << (8 - self.nbits)) as u8;
            self.out.push(byte);
        }
        self.out
    }
}

struct BitReader<'a> {
    data: &'a [u8],
    bit_pos: usize,
}

impl<'a> BitReader<'a> {
    fn new(data: &'a [u8]) -> Self {
        Self { data, bit_pos: 0 }
    }
    fn read_bits(&mut self, bits: u8) -> Result<u64> {
        if bits == 0 {
            return Ok(0);
        }
        let total = self.data.len().saturating_mul(8);
        if self.bit_pos + bits as usize > total {
            return Err(FreerarError::corrupt("FR archive: truncated compressed block"));
        }
        let mut v = 0u64;
        for _ in 0..bits {
            let byte = self.data[self.bit_pos >> 3];
            let bit = (byte >> (7 - (self.bit_pos & 7))) & 1;
            v = (v << 1) | bit as u64;
            self.bit_pos += 1;
        }
        Ok(v)
    }
}

// ---- canonical Huffman -----------------------------------------------------

struct HNode {
    left: i32,
    right: i32,
    symbol: i32,
}

/// Build canonical Huffman code lengths for the given symbol frequencies.
fn build_code_lengths(freqs: &[u32]) -> Vec<u8> {
    let n = freqs.len();
    let mut lengths = vec![0u8; n];
    let mut nodes: Vec<HNode> = Vec::with_capacity(n * 2);
    let mut heap: BinaryHeap<Reverse<(u64, usize)>> = BinaryHeap::new();
    let mut leaves = 0usize;
    for (sym, &f) in freqs.iter().enumerate() {
        if f > 0 {
            let idx = nodes.len();
            nodes.push(HNode { left: -1, right: -1, symbol: sym as i32 });
            heap.push(Reverse((f as u64, idx)));
            leaves += 1;
        }
    }
    if leaves == 0 {
        return lengths;
    }
    if leaves == 1 {
        for node in &nodes {
            if node.symbol >= 0 {
                lengths[node.symbol as usize] = 1;
            }
        }
        return lengths;
    }
    while heap.len() > 1 {
        let Reverse((f1, a)) = heap.pop().unwrap();
        let Reverse((f2, b)) = heap.pop().unwrap();
        let idx = nodes.len();
        nodes.push(HNode { left: a as i32, right: b as i32, symbol: -1 });
        heap.push(Reverse((f1 + f2, idx)));
    }
    let root = heap.pop().unwrap().0 .1;
    let mut stack = vec![(root, 0u32)];
    while let Some((idx, depth)) = stack.pop() {
        let node = &nodes[idx];
        if node.symbol >= 0 {
            // Token counts per 256 KiB block keep the tree depth well under 32.
            lengths[node.symbol as usize] = depth.min(32).max(1) as u8;
        } else {
            stack.push((node.left as usize, depth + 1));
            stack.push((node.right as usize, depth + 1));
        }
    }
    lengths
}

struct HuffEncoder {
    codes: Vec<u64>,
    lengths: Vec<u8>,
}

impl HuffEncoder {
    fn new(lengths: Vec<u8>) -> Self {
        let n = lengths.len();
        let mut codes = vec![0u64; n];
        let max_len = lengths.iter().copied().max().unwrap_or(0) as usize;
        if max_len > 0 {
            let mut bl_count = vec![0u32; max_len + 1];
            for &l in &lengths {
                if l > 0 {
                    bl_count[l as usize] += 1;
                }
            }
            let mut code = 0u64;
            let mut next = vec![0u64; max_len + 1];
            for bits in 1..=max_len {
                code = (code + bl_count[bits - 1] as u64) << 1;
                next[bits] = code;
            }
            for sym in 0..n {
                let l = lengths[sym] as usize;
                if l > 0 {
                    codes[sym] = next[l];
                    next[l] += 1;
                }
            }
        }
        Self { codes, lengths }
    }
    fn write(&self, bw: &mut BitWriter, sym: usize) {
        let l = self.lengths[sym];
        bw.write_bits(self.codes[sym], l);
    }
}

struct HuffDecoder {
    count: Vec<u32>,
    first_code: Vec<u64>,
    first_index: Vec<usize>,
    symbols: Vec<u16>,
    max_len: usize,
}

impl HuffDecoder {
    fn new(lengths: &[u8]) -> Result<Self> {
        let max_len = lengths.iter().copied().max().unwrap_or(0) as usize;
        if max_len > 32 {
            return Err(FreerarError::corrupt("FR archive: invalid Huffman code length"));
        }
        let mut count = vec![0u32; max_len + 1];
        for &l in lengths {
            if l as usize > max_len {
                return Err(FreerarError::corrupt("FR archive: invalid Huffman code length"));
            }
            if l > 0 {
                count[l as usize] += 1;
            }
        }
        if max_len > 0 {
            let mut total: u64 = 0;
            for bits in 1..=max_len {
                total = total.saturating_add((count[bits] as u64) << (max_len - bits));
            }
            if total > (1u64 << max_len) {
                return Err(FreerarError::corrupt("FR archive: oversubscribed Huffman table"));
            }
        }
        let mut first_code = vec![0u64; max_len + 1];
        let mut first_index = vec![0usize; max_len + 1];
        let mut code = 0u64;
        let mut idx = 0usize;
        for bits in 1..=max_len {
            code = (code + count[bits - 1] as u64) << 1;
            first_code[bits] = code;
            first_index[bits] = idx;
            idx += count[bits] as usize;
        }
        let mut symbols = vec![0u16; idx];
        let mut offs = first_index.clone();
        for (sym, &l) in lengths.iter().enumerate() {
            if l > 0 {
                let li = l as usize;
                if offs[li] >= symbols.len() {
                    return Err(FreerarError::corrupt("FR archive: invalid Huffman table"));
                }
                symbols[offs[li]] = sym as u16;
                offs[li] += 1;
            }
        }
        Ok(Self { count, first_code, first_index, symbols, max_len })
    }

    fn decode(&self, br: &mut BitReader) -> Result<u16> {
        if self.max_len == 0 {
            return Err(FreerarError::corrupt("FR archive: missing Huffman table"));
        }
        let mut code = 0u64;
        for bits in 1..=self.max_len {
            code = (code << 1) | br.read_bits(1)?;
            let cnt = self.count[bits] as u64;
            if cnt > 0 && code >= self.first_code[bits] {
                let delta = code - self.first_code[bits];
                if delta < cnt {
                    let idx = self.first_index[bits] + delta as usize;
                    return Ok(self.symbols[idx]);
                }
            }
        }
        Err(FreerarError::corrupt("FR archive: invalid Huffman code"))
    }
}

// ---- LZ77 + Huffman block compression --------------------------------------

#[derive(Debug, Clone, Copy)]
enum Token {
    Lit(u8),
    Match { len: u16, dist: u16 },
}

fn len_encode(len: u16) -> (usize, u8, u32) {
    for i in (0..LEN_BASE.len()).rev() {
        if len >= LEN_BASE[i] {
            return (i, LEN_EXTRA[i], (len - LEN_BASE[i]) as u32);
        }
    }
    (0, 0, 0)
}

fn dist_encode(dist: u16) -> (usize, u8, u32) {
    for i in (0..DIST_BASE.len()).rev() {
        if dist >= DIST_BASE[i] {
            return (i, DIST_EXTRA[i], (dist - DIST_BASE[i]) as u32);
        }
    }
    (0, 0, 0)
}

fn lz77_tokens(data: &[u8]) -> Vec<Token> {
    const HASH_SIZE: usize = 1 << 15;
    let n = data.len();
    if n < MIN_MATCH {
        return data.iter().map(|&b| Token::Lit(b)).collect();
    }
    let mut head = vec![-1i32; HASH_SIZE];
    let mut prev = vec![-1i32; n];
    let hash_at = |pos: usize| -> usize {
        let v = ((data[pos] as u32) << 16) | ((data[pos + 1] as u32) << 8) | data[pos + 2] as u32;
        (v.wrapping_mul(2_654_435_761u32) >> 17) as usize & (HASH_SIZE - 1)
    };
    let mut out = Vec::with_capacity(n / 2 + 16);
    let mut i = 0usize;
    while i < n {
        let mut best_len = 0usize;
        let mut best_dist = 0usize;
        if i + MIN_MATCH <= n {
            let h = hash_at(i);
            let max_len = (n - i).min(MAX_MATCH);
            let mut cand = head[h];
            let mut steps = 0usize;
            while cand >= 0 && steps < 96 {
                let c = cand as usize;
                let dist = i - c;
                if dist == 0 || dist > WINDOW {
                    break;
                }
                if best_len < max_len
                    && data[c] == data[i]
                    && data[c + best_len] == data[i + best_len]
                {
                    let mut l = 1usize;
                    while l < max_len && data[c + l] == data[i + l] {
                        l += 1;
                    }
                    if l > best_len {
                        best_len = l;
                        best_dist = dist;
                        if l == max_len {
                            break;
                        }
                    }
                }
                cand = prev[c];
                steps += 1;
            }
        }
        let use_match = best_len >= MIN_MATCH && !(best_len == 3 && best_dist > 4096);
        if use_match {
            out.push(Token::Match { len: best_len as u16, dist: best_dist as u16 });
            let end = i + best_len;
            let mut p = i;
            while p < end {
                if p + MIN_MATCH <= n {
                    let h = hash_at(p);
                    prev[p] = head[h];
                    head[h] = p as i32;
                }
                p += 1;
            }
            i = end;
        } else {
            out.push(Token::Lit(data[i]));
            if i + MIN_MATCH <= n {
                let h = hash_at(i);
                prev[i] = head[h];
                head[h] = i as i32;
            }
            i += 1;
        }
    }
    out
}

fn stored_block(raw: &[u8]) -> Vec<u8> {
    let mut v = Vec::with_capacity(9 + raw.len());
    v.push(0);
    v.extend_from_slice(&(raw.len() as u32).to_le_bytes());
    v.extend_from_slice(&(raw.len() as u32).to_le_bytes());
    v.extend_from_slice(raw);
    v
}

fn compress_frlz(raw: &[u8]) -> Vec<u8> {
    let tokens = lz77_tokens(raw);
    let mut lit_freq = vec![0u32; LITLEN_SYMS];
    let mut dist_freq = vec![0u32; DIST_SYMS];
    for tok in &tokens {
        match *tok {
            Token::Lit(b) => lit_freq[b as usize] += 1,
            Token::Match { len, dist } => {
                let (li, _, _) = len_encode(len);
                lit_freq[256 + li] += 1;
                let (di, _, _) = dist_encode(dist);
                dist_freq[di] += 1;
            }
        }
    }
    lit_freq[EOB_SYMBOL] += 1;
    let lit_lengths = build_code_lengths(&lit_freq);
    let dist_lengths = build_code_lengths(&dist_freq);
    let lit_enc = HuffEncoder::new(lit_lengths.clone());
    let dist_enc = HuffEncoder::new(dist_lengths.clone());
    let mut bw = BitWriter::new();
    for tok in &tokens {
        match *tok {
            Token::Lit(b) => lit_enc.write(&mut bw, b as usize),
            Token::Match { len, dist } => {
                let (li, le, lv) = len_encode(len);
                lit_enc.write(&mut bw, 256 + li);
                bw.write_bits(lv as u64, le);
                let (di, de, dv) = dist_encode(dist);
                dist_enc.write(&mut bw, di);
                bw.write_bits(dv as u64, de);
            }
        }
    }
    lit_enc.write(&mut bw, EOB_SYMBOL);
    let bits = bw.finish();
    let comp_len = BLOCK_TEMPLATE_LEN + bits.len();
    let mut out = Vec::with_capacity(9 + comp_len);
    out.push(1);
    out.extend_from_slice(&(raw.len() as u32).to_le_bytes());
    out.extend_from_slice(&(comp_len as u32).to_le_bytes());
    out.extend_from_slice(&lit_lengths);
    out.extend_from_slice(&dist_lengths);
    out.extend_from_slice(&bits);
    out
}

// ---- FR-X: adaptive range-coded LZ77 (high compression, 4 MiB window) ------

const PROB_INIT: u16 = 1024;
const RC_TOP: u32 = 1 << 24;

struct RangeEncoder {
    low: u64,
    range: u32,
    cache: u8,
    cache_size: u64,
    out: Vec<u8>,
}

impl RangeEncoder {
    fn new() -> Self {
        Self { low: 0, range: 0xFFFF_FFFF, cache: 0, cache_size: 1, out: Vec::new() }
    }
    fn shift_low(&mut self) {
        let low_hi = (self.low >> 32) as u32;
        if low_hi != 0 || (self.low as u32) < 0xFF00_0000 {
            let mut temp = self.cache;
            loop {
                self.out.push(temp.wrapping_add(low_hi as u8));
                temp = 0xFF;
                self.cache_size -= 1;
                if self.cache_size == 0 {
                    break;
                }
            }
            self.cache = ((self.low >> 24) & 0xFF) as u8;
        }
        self.cache_size += 1;
        self.low = (self.low & 0xFF_FFFF) << 8;
    }
    fn normalize(&mut self) {
        if self.range < RC_TOP {
            self.range <<= 8;
            self.shift_low();
        }
    }
    fn encode_bit(&mut self, prob: &mut u16, bit: u32) {
        let bound = (self.range >> 11) * (*prob as u32);
        if bit == 0 {
            self.range = bound;
            *prob += (2048 - *prob) >> 5;
        } else {
            self.low += bound as u64;
            self.range -= bound;
            *prob -= *prob >> 5;
        }
        self.normalize();
    }
    fn encode_direct_bits(&mut self, value: u32, bits: u8) {
        for i in (0..bits).rev() {
            self.range >>= 1;
            if ((value >> i) & 1) != 0 {
                self.low += self.range as u64;
            }
            self.normalize();
        }
    }
    fn finish(mut self) -> Vec<u8> {
        for _ in 0..5 {
            self.shift_low();
        }
        self.out
    }
}

struct RangeDecoder<'a> {
    data: &'a [u8],
    pos: usize,
    range: u32,
    code: u32,
}

impl<'a> RangeDecoder<'a> {
    fn new(data: &'a [u8]) -> Result<Self> {
        if data.len() < 5 {
            return Err(corrupt("FR archive: truncated range stream"));
        }
        let mut code = 0u32;
        for &b in &data[..5] {
            code = (code << 8) | b as u32;
        }
        Ok(Self { data, pos: 5, range: 0xFFFF_FFFF, code })
    }
    fn next_byte(&mut self) -> u32 {
        if self.pos < self.data.len() {
            let b = self.data[self.pos] as u32;
            self.pos += 1;
            b
        } else {
            0
        }
    }
    fn normalize(&mut self) {
        if self.range < RC_TOP {
            self.range <<= 8;
            self.code = (self.code << 8) | self.next_byte();
        }
    }
    fn decode_bit(&mut self, prob: &mut u16) -> u32 {
        let bound = (self.range >> 11) * (*prob as u32);
        let bit;
        if self.code < bound {
            self.range = bound;
            *prob += (2048 - *prob) >> 5;
            bit = 0;
        } else {
            self.code -= bound;
            self.range -= bound;
            *prob -= *prob >> 5;
            bit = 1;
        }
        self.normalize();
        bit
    }
    fn decode_direct_bits(&mut self, bits: u8) -> u32 {
        let mut v = 0u32;
        for _ in 0..bits {
            self.range >>= 1;
            let bit;
            if self.code >= self.range {
                self.code -= self.range;
                bit = 1;
            } else {
                bit = 0;
            }
            self.normalize();
            v = (v << 1) | bit;
        }
        v
    }
}

fn tree_encode(rc: &mut RangeEncoder, probs: &mut [u16], value: u32, bits: u8) {
    let mut node = 1usize;
    for i in (0..bits).rev() {
        let bit = (value >> i) & 1;
        rc.encode_bit(&mut probs[node], bit);
        node = (node << 1) | bit as usize;
    }
}

fn tree_decode(rc: &mut RangeDecoder, probs: &mut [u16], bits: u8) -> u32 {
    let mut node = 1usize;
    for _ in 0..bits {
        let bit = rc.decode_bit(&mut probs[node]);
        node = (node << 1) | bit as usize;
    }
    (node - (1usize << bits)) as u32
}

struct FrxModel {
    is_match: [u16; 5 * 8],
    is_rep: [u16; 5],
    rep_idx: [u16; 4],
    lit: Vec<u16>, // 128 contexts x 0x300 nodes (normal tree + matched-literals trees)
    len_norm: Vec<u16>,
    len_rep: Vec<u16>,
    dist_slot: [u16; 32],
    align: Vec<u16>, // 9 trees of 256 nodes, indexed by number of low bits (0..=8)
}

impl FrxModel {
    fn new() -> Self {
        Self {
            is_match: [PROB_INIT; 5 * 8],
            is_rep: [PROB_INIT; 5],
            rep_idx: [PROB_INIT; 4],
            lit: vec![PROB_INIT; 128 * 0x300],
            len_norm: vec![PROB_INIT; 1 << FRX_LEN_BITS],
            len_rep: vec![PROB_INIT; 1 << FRX_LEN_BITS],
            dist_slot: [PROB_INIT; 32],
            align: vec![PROB_INIT; (FRX_ALIGN_BITS + 1) * 256],
        }
    }
}

const FRX_MIN_MATCH: usize = 4;
/// FR-X match length limit: 12-bit length tree (len - 4 in 0..=4095).
const FRX_MAX_MATCH: usize = 4099;
const FRX_LEN_BITS: u8 = 12;
const FRX_ALIGN_BITS: usize = 8;

fn frx_best_at(
    raw: &[u8],
    head: &[i32],
    prev: &[i32],
    reps: &[u32; 4],
    i: usize,
    depth: usize,
) -> (Option<(usize, usize)>, usize, usize) {
    let n = raw.len();
    if i + FRX_MIN_MATCH > n {
        return (None, 0, 0);
    }
    let max_len = (n - i).min(FRX_MAX_MATCH);
    let mut best_rep: Option<(usize, usize)> = None;
    for (r, &rd) in reps.iter().enumerate() {
        let d = rd as usize;
        if d > 0 && d <= i {
            let c = i - d;
            if raw[c..c + FRX_MIN_MATCH] == raw[i..i + FRX_MIN_MATCH] {
                let mut l = FRX_MIN_MATCH;
                while l < max_len && raw[c + l] == raw[i + l] {
                    l += 1;
                }
                if best_rep.map_or(true, |(_, bl)| l > bl) {
                    best_rep = Some((r, l));
                }
            }
        }
    }
    let hash_at = |p: usize| -> usize {
        let v = u32::from_le_bytes([raw[p], raw[p + 1], raw[p + 2], raw[p + 3]]);
        (v.wrapping_mul(2_654_435_761) >> (32 - 20)) as usize & ((1usize << 20) - 1)
    };
    let mut best_len = 0usize;
    let mut best_dist = 0usize;
    let h = hash_at(i);
    let mut cand = head[h];
    let mut steps = 0usize;
    let first = &raw[i..i + FRX_MIN_MATCH];
    while cand >= 0 && steps < depth {
        let c = cand as usize;
        let dist = i - c;
        if dist == 0 {
            break;
        }
        if best_len < max_len
            && raw[c..c + FRX_MIN_MATCH] == *first
            && raw[c + best_len] == raw[i + best_len]
        {
            let mut l = FRX_MIN_MATCH;
            while l < max_len && raw[c + l] == raw[i + l] {
                l += 1;
            }
            if l > best_len {
                best_len = l;
                best_dist = dist;
                if l == max_len {
                    break;
                }
            }
        }
        cand = prev[c];
        steps += 1;
    }
    (best_rep, best_len, best_dist)
}

fn compress_frx(raw: &[u8], level: i32) -> Vec<u8> {
    const HASH_BITS: usize = 20;
    const HASH_SIZE: usize = 1 << HASH_BITS;
    let n = raw.len();
    let mut rc = RangeEncoder::new();
    let mut m = FrxModel::new();
    let mut reps: [u32; 4] = [0; 4];
    let mut head = vec![-1i32; HASH_SIZE];
    let mut prev = vec![-1i32; n];
    let depth: usize = match level {
        5 => 32,
        6 => 64,
        7 => 128,
        8 => 192,
        _ => 320,
    };
    let hash_at = |p: usize| -> usize {
        let v = u32::from_le_bytes([raw[p], raw[p + 1], raw[p + 2], raw[p + 3]]);
        (v.wrapping_mul(2_654_435_761) >> (32 - HASH_BITS)) as usize
    };
    let mut last_byte: u8 = 0;
    let mut state: usize = 0;
    let mut prev_was_match = false;
    let mut i = 0usize;
    while i < n {
        let pos_ctx = i & 7;
        let is_match_idx = state * 8 + pos_ctx;
        let (best_rep, mut best_len, mut best_dist) =
            frx_best_at(raw, &head, &prev, &reps, i, depth);
        let mut chosen_rep = best_rep.filter(|&(_, rl)| rl + 2 >= best_len);
        // Short matches far away cost more than literals; skip them.
        if chosen_rep.is_none() && best_len >= FRX_MIN_MATCH {
            let min_len = if best_dist > 1 << 16 { 6 } else if best_dist > 1 << 12 { 5 } else { 4 };
            if best_len < min_len {
                best_len = 0;
                best_dist = 0;
            }
        }
        // Lazy matching for normal matches: if the next byte starts a clearly
        // longer match, emit a literal here instead.
        if chosen_rep.is_none() && best_len >= FRX_MIN_MATCH && i + 1 + FRX_MIN_MATCH <= n {
            let (nrep, nlen, _) = frx_best_at(raw, &head, &prev, &reps, i + 1, depth.min(96));
            let next_best = nrep.map_or(nlen, |(_, rl)| rl.max(nlen));
            if next_best > best_len + 1 {
                best_len = 0;
                best_dist = 0;
                chosen_rep = None;
            }
        }
        if let Some((ri, rl)) = chosen_rep {
            rc.encode_bit(&mut m.is_match[is_match_idx], 1);
            rc.encode_bit(&mut m.is_rep[state], 1);
            tree_encode(&mut rc, &mut m.len_rep, (rl - FRX_MIN_MATCH) as u32, FRX_LEN_BITS);
            tree_encode(&mut rc, &mut m.rep_idx, ri as u32, 2);
            let d = reps[ri];
            for k in (1..=ri).rev() {
                reps[k] = reps[k - 1];
            }
            reps[0] = d;
            let end = i + rl;
            let mut p = i;
            while p < end {
                if p + FRX_MIN_MATCH <= n {
                    let h = hash_at(p);
                    prev[p] = head[h];
                    head[h] = p as i32;
                }
                p += 1;
            }
            last_byte = raw[end - 1];
            prev_was_match = true;
            state = 1;
            i = end;
            continue;
        }
        if best_len >= FRX_MIN_MATCH {
            rc.encode_bit(&mut m.is_match[is_match_idx], 1);
            rc.encode_bit(&mut m.is_rep[state], 0);
            tree_encode(&mut rc, &mut m.len_norm, (best_len - FRX_MIN_MATCH) as u32, FRX_LEN_BITS);
            let d = (best_dist - 1) as u32;
            let slot = if d == 0 { 0 } else { 32 - d.leading_zeros() as usize };
            tree_encode(&mut rc, &mut m.dist_slot, slot as u32, 5);
            if slot > 0 {
                let extra = d - (1u32 << (slot - 1));
                let eb = slot - 1;
                let low = eb.min(FRX_ALIGN_BITS);
                let high_bits = eb - low;
                if high_bits > 0 {
                    rc.encode_direct_bits(extra >> low, high_bits as u8);
                }
                if low > 0 {
                    let low_val = extra & ((1u32 << low) - 1);
                    let off = low * 256;
                    tree_encode(&mut rc, &mut m.align[off..off + 256], low_val, low as u8);
                }
            }
            reps[3] = reps[2];
            reps[2] = reps[1];
            reps[1] = reps[0];
            reps[0] = best_dist as u32;
            let end = i + best_len;
            let mut p = i;
            while p < end {
                if p + FRX_MIN_MATCH <= n {
                    let h = hash_at(p);
                    prev[p] = head[h];
                    head[h] = p as i32;
                }
                p += 1;
            }
            last_byte = raw[end - 1];
            prev_was_match = true;
            state = 0;
            i = end;
        } else {
            rc.encode_bit(&mut m.is_match[is_match_idx], 0);
            let ctx = (pos_ctx << 4) | ((last_byte >> 4) as usize);
            let base = ctx * 0x300;
            let byte = raw[i] as u32;
            let rep0 = reps[0] as usize;
            let matched_mode = prev_was_match && rep0 > 0 && rep0 <= i;
            let match_byte = if matched_mode { raw[i - rep0] } else { 0 };
            let mut matched = matched_mode;
            let mut node = 1usize;
            for b in (0..8).rev() {
                let bit = (byte >> b) & 1;
                let idx = if matched {
                    let match_bit = ((match_byte >> b) & 1) as usize;
                    (1 + match_bit) << 8 | node
                } else {
                    node
                };
                rc.encode_bit(&mut m.lit[base + idx], bit);
                if matched && (((match_byte >> b) & 1) as u32) != bit {
                    matched = false;
                }
                node = (node << 1) | bit as usize;
            }
            if i + FRX_MIN_MATCH <= n {
                let h = hash_at(i);
                prev[i] = head[h];
                head[h] = i as i32;
            }
            last_byte = raw[i];
            prev_was_match = false;
            state = (state + 1).min(4);
            i += 1;
        }
    }
    rc.finish()
}

fn decompress_frx(data: &[u8], raw_len: usize) -> Result<Vec<u8>> {
    let mut rc = RangeDecoder::new(data)?;
    let mut m = FrxModel::new();
    let mut reps: [u32; 4] = [0; 4];
    let mut out: Vec<u8> = Vec::with_capacity(raw_len);
    let mut state: usize = 0;
    let mut last_byte: u8 = 0;
    let mut prev_was_match = false;
    while out.len() < raw_len {
        let pos_ctx = out.len() & 7;
        let is_match_idx = state * 8 + pos_ctx;
        let is_match = rc.decode_bit(&mut m.is_match[is_match_idx]);
        if is_match == 0 {
            let ctx = (pos_ctx << 4) | ((last_byte >> 4) as usize);
            let base = ctx * 0x300;
            let rep0 = reps[0] as usize;
            let matched_mode = prev_was_match && rep0 > 0 && rep0 <= out.len();
            let match_byte = if matched_mode { out[out.len() - rep0] } else { 0 };
            let mut matched = matched_mode;
            let mut node = 1usize;
            for step in 0..8 {
                let b = 7 - step;
                let idx = if matched {
                    let match_bit = ((match_byte >> b) & 1) as usize;
                    (1 + match_bit) << 8 | node
                } else {
                    node
                };
                let bit = rc.decode_bit(&mut m.lit[base + idx]);
                if matched && (((match_byte >> b) & 1) as u32) != bit {
                    matched = false;
                }
                node = (node << 1) | bit as usize;
            }
            let byte = (node - 256) as u8;
            out.push(byte);
            last_byte = byte;
            prev_was_match = false;
            state = (state + 1).min(4);
        } else {
            let is_rep = rc.decode_bit(&mut m.is_rep[state]);
            if is_rep != 0 {
                let len = tree_decode(&mut rc, &mut m.len_rep, FRX_LEN_BITS) as usize + FRX_MIN_MATCH;
                let ri = tree_decode(&mut rc, &mut m.rep_idx, 2) as usize;
                if ri >= 4 {
                    return Err(corrupt("FR archive: invalid rep index"));
                }
                let d = reps[ri] as usize;
                if d == 0 || d > out.len() {
                    return Err(corrupt("FR archive: invalid rep distance"));
                }
                if out.len() + len > raw_len {
                    return Err(corrupt("FR archive: block overrun"));
                }
                for k in (1..=ri).rev() {
                    reps[k] = reps[k - 1];
                }
                reps[0] = d as u32;
                for _ in 0..len {
                    let b = out[out.len() - d];
                    out.push(b);
                }
                last_byte = *out.last().unwrap();
                prev_was_match = true;
                state = 1;
            } else {
                let len = tree_decode(&mut rc, &mut m.len_norm, FRX_LEN_BITS) as usize + FRX_MIN_MATCH;
                let slot = tree_decode(&mut rc, &mut m.dist_slot, 5) as usize;
                if slot > 29 {
                    return Err(corrupt("FR archive: invalid distance slot"));
                }
                let d = if slot == 0 {
                    0u32
                } else {
                    let eb = slot - 1;
                    let low = eb.min(FRX_ALIGN_BITS);
                    let high_bits = eb - low;
                    let high = if high_bits > 0 { rc.decode_direct_bits(high_bits as u8) } else { 0 };
                    let low_val = if low > 0 {
                        let off = low * 256;
                        tree_decode(&mut rc, &mut m.align[off..off + 256], low as u8)
                    } else {
                        0
                    };
                    (1u32 << (slot - 1)) + (high << low) + low_val
                };
                let dist = d as usize + 1;
                if dist > out.len() {
                    return Err(corrupt("FR archive: invalid match distance"));
                }
                if out.len() + len > raw_len {
                    return Err(corrupt("FR archive: block overrun"));
                }
                reps[3] = reps[2];
                reps[2] = reps[1];
                reps[1] = reps[0];
                reps[0] = dist as u32;
                for _ in 0..len {
                    let b = out[out.len() - dist];
                    out.push(b);
                }
                last_byte = *out.last().unwrap();
                prev_was_match = true;
                state = 0;
            }
        }
    }
    Ok(out)
}

fn compress_block(raw: &[u8], level: i32) -> Vec<u8> {
    if level <= 0 || raw.is_empty() {
        return stored_block(raw);
    }
    let payload = if level >= 5 {
        let data = compress_frx(raw, level);
        if data.len() < 5 {
            return stored_block(raw);
        }
        let mut p = Vec::with_capacity(9 + data.len());
        p.push(2);
        p.extend_from_slice(&(raw.len() as u32).to_le_bytes());
        p.extend_from_slice(&(data.len() as u32).to_le_bytes());
        p.extend_from_slice(&data);
        p
    } else {
        compress_frlz(raw)
    };
    if payload.len() >= 9 + raw.len() {
        stored_block(raw)
    } else {
        payload
    }
}

fn decompress_block(payload: &[u8]) -> Result<Vec<u8>> {
    if payload.len() < 9 {
        return Err(FreerarError::corrupt("FR archive: truncated block header"));
    }
    let method = payload[0];
    let raw_len = u32::from_le_bytes(payload[1..5].try_into().unwrap()) as usize;
    let comp_len = u32::from_le_bytes(payload[5..9].try_into().unwrap()) as usize;
    if raw_len > MAX_DECODE_BLOCK || comp_len > MAX_DECODE_BLOCK + BLOCK_TEMPLATE_LEN + 64 {
        return Err(FreerarError::corrupt("FR archive: block too large"));
    }
    if 9usize.checked_add(comp_len) != Some(payload.len()) {
        return Err(FreerarError::corrupt("FR archive: block size mismatch"));
    }
    match method {
        0 => {
            if comp_len != raw_len {
                return Err(FreerarError::corrupt("FR archive: stored block size mismatch"));
            }
            Ok(payload[9..].to_vec())
        }
        1 => {
            if comp_len < BLOCK_TEMPLATE_LEN {
                return Err(FreerarError::corrupt("FR archive: compressed block too short"));
            }
            let lit_lengths = &payload[9..9 + LITLEN_SYMS];
            let dist_lengths = &payload[9 + LITLEN_SYMS..9 + BLOCK_TEMPLATE_LEN];
            let lit_dec = HuffDecoder::new(lit_lengths)?;
            let dist_dec = HuffDecoder::new(dist_lengths)?;
            let mut br = BitReader::new(&payload[9 + BLOCK_TEMPLATE_LEN..]);
            let mut out = Vec::with_capacity(raw_len);
            loop {
                let sym = lit_dec.decode(&mut br)? as usize;
                if sym == EOB_SYMBOL {
                    break;
                }
                if sym < 256 {
                    if out.len() >= raw_len {
                        return Err(FreerarError::corrupt("FR archive: block overrun"));
                    }
                    out.push(sym as u8);
                } else if sym < 256 + LEN_BASE.len() {
                    let li = sym - 256;
                    let extra = br.read_bits(LEN_EXTRA[li])? as usize;
                    let len = LEN_BASE[li] as usize + extra;
                    let dsym = dist_dec.decode(&mut br)? as usize;
                    if dsym >= DIST_SYMS {
                        return Err(FreerarError::corrupt("FR archive: invalid distance code"));
                    }
                    let dextra = br.read_bits(DIST_EXTRA[dsym])? as usize;
                    let dist = DIST_BASE[dsym] as usize + dextra;
                    if dist == 0 || dist > out.len() {
                        return Err(FreerarError::corrupt("FR archive: invalid match distance"));
                    }
                    if out.len().saturating_add(len) > raw_len {
                        return Err(FreerarError::corrupt("FR archive: block overrun"));
                    }
                    for _ in 0..len {
                        let b = out[out.len() - dist];
                        out.push(b);
                    }
                } else {
                    return Err(FreerarError::corrupt("FR archive: invalid literal/length symbol"));
                }
            }
            if out.len() != raw_len {
                return Err(FreerarError::corrupt("FR archive: block size mismatch"));
            }
            Ok(out)
        }
        2 => {
            let out = decompress_frx(&payload[9..], raw_len)?;
            if out.len() != raw_len {
                return Err(corrupt("FR archive: block size mismatch"));
            }
            Ok(out)
        }
        _ => Err(FreerarError::corrupt("FR archive: unknown block compression method")),
    }
}

// ---- archive model ---------------------------------------------------------

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FrKind {
    File,
    Dir,
    Symlink,
}

#[derive(Debug, Clone)]
pub struct FrEntry {
    pub name: String,
    pub kind: FrKind,
    /// Permission bits only (e.g. 0o755).
    pub mode: u32,
    pub mtime: i64,
    pub size: u64,
    pub stored_size: u64,
    pub data_offset: u64,
    pub crc32: u32,
    pub link: String,
}

#[derive(Debug, Clone)]
pub struct FrArchive {
    pub entries: Vec<FrEntry>,
    pub toc_offset: u64,
    pub file_size: u64,
}

pub fn looks_like_fr(path: &Path) -> bool {
    let Ok(mut f) = File::open(path) else {
        return false;
    };
    let mut magic = [0u8; 8];
    f.read_exact(&mut magic).is_ok() && &magic == MAGIC
}

fn corrupt(msg: impl Into<String>) -> FreerarError {
    FreerarError::corrupt(msg)
}

struct SliceCursor<'a> {
    data: &'a [u8],
    pos: usize,
}

impl<'a> SliceCursor<'a> {
    fn new(data: &'a [u8]) -> Self {
        Self { data, pos: 0 }
    }
    fn remaining(&self) -> usize {
        self.data.len().saturating_sub(self.pos)
    }
    fn take(&mut self, n: usize) -> Result<&'a [u8]> {
        if self.remaining() < n {
            return Err(corrupt("FR archive: truncated table of contents"));
        }
        let s = &self.data[self.pos..self.pos + n];
        self.pos += n;
        Ok(s)
    }
    fn u8(&mut self) -> Result<u8> {
        Ok(self.take(1)?[0])
    }
    fn u32(&mut self) -> Result<u32> {
        Ok(u32::from_le_bytes(self.take(4)?.try_into().unwrap()))
    }
    fn u64(&mut self) -> Result<u64> {
        Ok(u64::from_le_bytes(self.take(8)?.try_into().unwrap()))
    }
    fn i64(&mut self) -> Result<i64> {
        Ok(i64::from_le_bytes(self.take(8)?.try_into().unwrap()))
    }
}

pub fn read_archive(path: &Path) -> Result<FrArchive> {
    let mut f = File::open(path)
        .map_err(|e| FreerarError::general(format!("cannot open {}: {e}", path.display())))?;
    let file_size = f.metadata().map(|m| m.len()).unwrap_or(0);
    let mut head = [0u8; HEADER_SIZE as usize];
    f.read_exact(&mut head)
        .map_err(|_| FreerarError::unsupported("Not a FreeRAR (.fr) archive (file too short)"))?;
    if &head[0..8] != MAGIC {
        return Err(FreerarError::unsupported("Not a FreeRAR (.fr) archive"));
    }
    let flags = u32::from_le_bytes(head[8..12].try_into().unwrap());
    if flags != 0 {
        return Err(FreerarError::unsupported(format!("unsupported FR archive flags: {flags:#x}")));
    }
    let toc_offset = u64::from_le_bytes(head[16..24].try_into().unwrap());
    let entry_count = u64::from_le_bytes(head[24..32].try_into().unwrap());
    if toc_offset < HEADER_SIZE || toc_offset.saturating_add(8) > file_size {
        return Err(corrupt("FR archive: invalid table-of-contents offset"));
    }
    if entry_count > 10_000_000 {
        return Err(corrupt("FR archive: unreasonable entry count"));
    }
    let toc_len = (file_size - toc_offset) as usize;
    if toc_len > 512 * 1024 * 1024 {
        return Err(corrupt("FR archive: table of contents too large"));
    }
    f.seek(SeekFrom::Start(toc_offset))
        .map_err(|e| FreerarError::corrupt(format!("FR archive: seek failed: {e}")))?;
    let mut toc = vec![0u8; toc_len];
    f.read_exact(&mut toc)
        .map_err(|_| corrupt("FR archive: truncated table of contents"))?;
    if toc.len() < 8 || &toc[..8] != TOC_MAGIC {
        return Err(corrupt("FR archive: bad table-of-contents magic"));
    }
    let mut cur = SliceCursor::new(&toc[8..]);
    let mut entries = Vec::with_capacity(entry_count.min(65_536) as usize);
    for _ in 0..entry_count {
        let kind_b = cur.u8()?;
        let kind = match kind_b {
            0 => FrKind::File,
            1 => FrKind::Dir,
            2 => FrKind::Symlink,
            other => return Err(corrupt(format!("FR archive: unknown entry type {other}"))),
        };
        let mode = cur.u32()? & 0o7777;
        let mtime = cur.i64()?;
        let size = cur.u64()?;
        let stored_size = cur.u64()?;
        let data_offset = cur.u64()?;
        let crc32 = cur.u32()?;
        let name_len = cur.u32()? as usize;
        let link_len = cur.u32()? as usize;
        if name_len == 0 || name_len > 1_048_576 || link_len > 1_048_576 {
            return Err(corrupt("FR archive: invalid entry name/link length"));
        }
        let name_bytes = cur.take(name_len)?;
        let link_bytes = cur.take(link_len)?;
        let name = String::from_utf8_lossy(name_bytes).into_owned();
        let link = String::from_utf8_lossy(link_bytes).into_owned();
        if kind == FrKind::File {
            if size > 0 && stored_size < 9 {
                return Err(corrupt("FR archive: file entry data is too short"));
            }
            if stored_size > 0 {
                let end = data_offset.checked_add(stored_size).ok_or_else(|| corrupt("FR archive: data offset overflow"))?;
                if data_offset < HEADER_SIZE || end > toc_offset {
                    return Err(corrupt("FR archive: entry data is outside the archive"));
                }
            }
        }
        entries.push(FrEntry { name, kind, mode, mtime, size, stored_size, data_offset, crc32, link });
    }
    Ok(FrArchive { entries, toc_offset, file_size })
}

pub fn list_result(arch: &FrArchive) -> ListResult {
    let mut out = ListResult { ok: true, code: 0, error: String::new(), entries: Vec::new(), total_size: 0 };
    for e in &arch.entries {
        let mode = match e.kind {
            FrKind::Dir => 0o040000 | e.mode,
            FrKind::Symlink => 0o120000 | e.mode,
            FrKind::File => 0o100000 | e.mode,
        };
        let is_dir = e.kind == FrKind::Dir;
        let is_symlink = e.kind == FrKind::Symlink;
        let size = if e.kind == FrKind::File { e.size as i64 } else { 0 };
        out.total_size += size.max(0) as u64;
        out.entries.push(Entry {
            path: e.name.clone(),
            size,
            mtime: e.mtime,
            mode,
            is_dir,
            is_symlink,
            is_encrypted: false,
            symlink: if is_symlink { e.link.clone() } else { String::new() },
        });
    }
    out
}

/// Stream decompressed bytes of `entry` into `on_chunk` (return false to stop).
/// Returns `(bytes_produced, verified)`; `verified` is true only after the whole
/// entry was decompressed and its size and CRC32 matched.
pub fn stream_entry<F: FnMut(&[u8]) -> bool>(
    path: &Path,
    entry: &FrEntry,
    max_bytes: Option<u64>,
    on_chunk: &mut F,
) -> Result<(u64, bool)> {
    if entry.kind != FrKind::File || entry.size == 0 {
        return Ok((0, true));
    }
    let mut f = File::open(path)
        .map_err(|e| FreerarError::general(format!("cannot open {}: {e}", path.display())))?;
    f.seek(SeekFrom::Start(entry.data_offset))
        .map_err(|e| corrupt(format!("FR archive: seek failed: {e}")))?;
    let mut remaining = entry.stored_size;
    let mut produced = 0u64;
    let mut crc = Crc32::new();
    while remaining > 0 {
        if let Some(limit) = max_bytes {
            if produced >= limit {
                return Ok((produced, false));
            }
        }
        if remaining < 9 {
            return Err(corrupt("FR archive: truncated entry data"));
        }
        let mut hdr = [0u8; 9];
        f.read_exact(&mut hdr)
            .map_err(|_| corrupt("FR archive: truncated entry data"))?;
        remaining -= 9;
        let comp_len = u32::from_le_bytes(hdr[5..9].try_into().unwrap()) as u64;
        if comp_len > remaining || comp_len > (MAX_DECODE_BLOCK + BLOCK_TEMPLATE_LEN + 64) as u64 {
            return Err(corrupt("FR archive: invalid block length"));
        }
        let mut payload = vec![0u8; 9 + comp_len as usize];
        payload[..9].copy_from_slice(&hdr);
        f.read_exact(&mut payload[9..])
            .map_err(|_| corrupt("FR archive: truncated entry data"))?;
        remaining -= comp_len;
        let block = decompress_block(&payload)?;
        let mut off = 0usize;
        while off < block.len() {
            if let Some(limit) = max_bytes {
                if produced >= limit {
                    return Ok((produced, false));
                }
            }
            let mut take = block.len() - off;
            if let Some(limit) = max_bytes {
                let rem = limit.saturating_sub(produced) as usize;
                if take > rem {
                    take = rem;
                }
            }
            let slice = &block[off..off + take];
            if produced.saturating_add(take as u64) > entry.size {
                return Err(corrupt("FR archive: entry size mismatch"));
            }
            crc.update(slice);
            produced += take as u64;
            off += take;
            if !on_chunk(slice) {
                return Ok((produced, false));
            }
        }
    }
    if produced != entry.size {
        return Err(corrupt(format!("FR archive: size mismatch for '{}'", entry.name)));
    }
    if crc.finalize() != entry.crc32 {
        return Err(corrupt(format!("FR archive: CRC mismatch for '{}'", entry.name)));
    }
    Ok((produced, true))
}

// ---- creation --------------------------------------------------------------

fn now_secs() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs() as i64)
        .unwrap_or(0)
}

fn write_blocks_from_reader<R: Read>(
    file: &mut File,
    reader: &mut R,
    level: i32,
    mut on_block: impl FnMut(u64) -> bool,
) -> Result<(u64, u64, u32)> {
    let mut raw_total = 0u64;
    let mut stored_total = 0u64;
    let mut crc = Crc32::new();
    let block_size = if level >= 5 { frx_block_size(level) } else { BLOCK_RAW_MAX };
    let mut buf = vec![0u8; block_size];
    loop {
        let mut filled = 0usize;
        while filled < buf.len() {
            match reader.read(&mut buf[filled..]) {
                Ok(0) => break,
                Ok(n) => filled += n,
                Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
                Err(e) => return Err(FreerarError::general(format!("read error: {e}"))),
            }
        }
        if filled == 0 {
            break;
        }
        let raw = &buf[..filled];
        crc.update(raw);
        let payload = compress_block(raw, level);
        file.write_all(&payload)
            .map_err(|e| FreerarError::general(format!("error writing archive: {e}")))?;
        raw_total += filled as u64;
        stored_total += payload.len() as u64;
        if !on_block(raw_total) {
            return Err(FreerarError::general("Cancelled"));
        }
        if filled < buf.len() {
            break;
        }
    }
    Ok((raw_total, stored_total, crc.finalize()))
}

fn put_u32(v: &mut Vec<u8>, x: u32) {
    v.extend_from_slice(&x.to_le_bytes());
}
fn put_u64(v: &mut Vec<u8>, x: u64) {
    v.extend_from_slice(&x.to_le_bytes());
}
fn put_i64(v: &mut Vec<u8>, x: i64) {
    v.extend_from_slice(&x.to_le_bytes());
}

pub fn create_fr(
    archive_path: &str,
    items: &[CreateItem],
    opts: &CreateOptions,
    ctx: &OpContext,
) -> Result<ResultInfo> {
    if archive_path.is_empty() {
        return Err(FreerarError::general("no output archive path"));
    }
    let level = opts.level.clamp(0, 9);
    let total_bytes: u64 = items
        .iter()
        .filter(|i| !matches!(i.source, CreateSource::Dir) && !matches!(i.source, CreateSource::Symlink(_)))
        .map(|i| i.size)
        .sum();
    let ticks = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_nanos())
        .unwrap_or(0);
    let tmp_path = format!("{archive_path}.part-{ticks}");
    let tmp_fs = Path::new(&tmp_path);
    let out_path = Path::new(archive_path);
    let total_entries = items.len() as u32;

    let mut file = OpenOptions::new()
        .create(true)
        .truncate(true)
        .read(true)
        .write(true)
        .open(tmp_fs)
        .map_err(|e| FreerarError::general(format!("cannot create archive: {e}")))?;
    let cleanup = |_f: File| {
        let _ = fs::remove_file(tmp_fs);
    };
    if let Err(e) = file.write_all(&[0u8; HEADER_SIZE as usize]) {
        drop(file);
        cleanup(File::open(tmp_fs).unwrap_or_else(|_| File::open("/dev/null").unwrap()));
        return Err(FreerarError::general(format!("error writing archive: {e}")));
    }

    let mut entries: Vec<FrEntry> = Vec::with_capacity(items.len());
    let mut bytes_done: u64 = 0;
    let result: Result<()> = (|| {
        for (i, it) in items.iter().enumerate() {
            let mut name = it.name.replace('\\', "/");
            while name.ends_with('/') {
                name.pop();
            }
            if name.is_empty() {
                continue;
            }
            let idx = i as u32 + 1;
            let mtime = if it.mtime > 0 { it.mtime } else { now_secs() };
            match &it.source {
                CreateSource::Dir => {
                    let perm = if it.mode & 0o777 == 0 { 0o755 } else { it.mode & 0o777 };
                    entries.push(FrEntry {
                        name: name.clone(),
                        kind: FrKind::Dir,
                        mode: perm,
                        mtime,
                        size: 0,
                        stored_size: 0,
                        data_offset: 0,
                        crc32: 0,
                        link: String::new(),
                    });
                }
                CreateSource::Symlink(target) => {
                    entries.push(FrEntry {
                        name: name.clone(),
                        kind: FrKind::Symlink,
                        mode: 0o777,
                        mtime,
                        size: 0,
                        stored_size: 0,
                        data_offset: 0,
                        crc32: 0,
                        link: target.clone(),
                    });
                }
                CreateSource::File(path) => {
                    let perm = if it.mode & 0o777 == 0 { 0o644 } else { it.mode & 0o777 };
                    let data_offset = file
                        .stream_position()
                        .map_err(|e| FreerarError::general(format!("seek failed: {e}")))?;
                    let mut src = File::open(path)
                        .map_err(|e| FreerarError::general(format!("cannot open {}: {e}", path.display())))?;
                    let base_done = bytes_done;
                    let (size, stored_size, crc32) = write_blocks_from_reader(&mut file, &mut src, level, |file_bytes| {
                        ctx.emit(Progress {
                            entry_index: idx,
                            entry_count: total_entries,
                            bytes_done: base_done + file_bytes,
                            bytes_total: total_bytes.max(base_done + file_bytes),
                            current: name.clone(),
                        });
                        !ctx.cancelled()
                    })?;
                    bytes_done = base_done + size;
                    entries.push(FrEntry {
                        name: name.clone(),
                        kind: FrKind::File,
                        mode: perm,
                        mtime,
                        size,
                        stored_size,
                        data_offset,
                        crc32,
                        link: String::new(),
                    });
                }
                CreateSource::Synthetic(data) => {
                    let data_offset = file
                        .stream_position()
                        .map_err(|e| FreerarError::general(format!("seek failed: {e}")))?;
                    let mut src = Cursor::new(data.as_slice());
                    let base_done = bytes_done;
                    let (size, stored_size, crc32) = write_blocks_from_reader(&mut file, &mut src, level, |file_bytes| {
                        ctx.emit(Progress {
                            entry_index: idx,
                            entry_count: total_entries,
                            bytes_done: base_done + file_bytes,
                            bytes_total: total_bytes.max(base_done + file_bytes),
                            current: name.clone(),
                        });
                        !ctx.cancelled()
                    })?;
                    bytes_done = base_done + size;
                    entries.push(FrEntry {
                        name: name.clone(),
                        kind: FrKind::File,
                        mode: 0o644,
                        mtime,
                        size,
                        stored_size,
                        data_offset,
                        crc32,
                        link: String::new(),
                    });
                }
            }
            ctx.emit(Progress {
                entry_index: idx,
                entry_count: total_entries,
                bytes_done,
                bytes_total: total_bytes.max(bytes_done),
                current: name,
            });
            if ctx.cancelled() {
                return Err(FreerarError::general("Cancelled"));
            }
        }
        Ok(())
    })();
    if let Err(e) = result {
        drop(file);
        let _ = fs::remove_file(tmp_fs);
        return Err(e);
    }

    // Table of contents.
    let write_result: Result<()> = (|| {
        let toc_offset = file
            .stream_position()
            .map_err(|e| FreerarError::general(format!("seek failed: {e}")))?;
        let mut toc = Vec::new();
        toc.extend_from_slice(TOC_MAGIC);
        for e in &entries {
            toc.push(match e.kind {
                FrKind::File => 0,
                FrKind::Dir => 1,
                FrKind::Symlink => 2,
            });
            put_u32(&mut toc, e.mode);
            put_i64(&mut toc, e.mtime);
            put_u64(&mut toc, e.size);
            put_u64(&mut toc, e.stored_size);
            put_u64(&mut toc, e.data_offset);
            put_u32(&mut toc, e.crc32);
            let nb = e.name.as_bytes();
            let lb = e.link.as_bytes();
            put_u32(&mut toc, nb.len() as u32);
            put_u32(&mut toc, lb.len() as u32);
            toc.extend_from_slice(nb);
            toc.extend_from_slice(lb);
        }
        file.write_all(&toc)
            .map_err(|e| FreerarError::general(format!("error writing archive: {e}")))?;
        let mut head = [0u8; HEADER_SIZE as usize];
        head[0..8].copy_from_slice(MAGIC);
        head[16..24].copy_from_slice(&toc_offset.to_le_bytes());
        head[24..32].copy_from_slice(&(entries.len() as u64).to_le_bytes());
        file.seek(SeekFrom::Start(0))
            .map_err(|e| FreerarError::general(format!("seek failed: {e}")))?;
        file.write_all(&head)
            .map_err(|e| FreerarError::general(format!("error writing archive: {e}")))?;
        file.flush()
            .map_err(|e| FreerarError::general(format!("error writing archive: {e}")))?;
        Ok(())
    })();
    drop(file);
    if let Err(e) = write_result {
        let _ = fs::remove_file(tmp_fs);
        return Err(e);
    }
    match fs::rename(tmp_fs, out_path) {
        Ok(()) => {}
        Err(_) => {
            #[cfg(windows)]
            {
                let _ = fs::remove_file(out_path);
                if fs::rename(tmp_fs, out_path).is_ok() {
                    return Ok(ResultInfo::ok(entries.len() as i32, 0, bytes_done));
                }
            }
            let _ = fs::remove_file(tmp_fs);
            return Err(FreerarError::general("cannot move archive into place"));
        }
    }
    Ok(ResultInfo::ok(entries.len() as i32, 0, bytes_done))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::format::FormatId;
    use crate::options::WriteCrypto;

    fn temp_dir(tag: &str) -> std::path::PathBuf {
        let base = std::env::temp_dir();
        let uniq = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos();
        let dir = base.join(format!("freerar-fr-{tag}-{}-{uniq}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    fn roundtrip_block(data: &[u8], level: i32) -> Vec<u8> {
        let payload = compress_block(data, level);
        decompress_block(&payload).unwrap()
    }

    fn pseudo_random(len: usize, seed: u64) -> Vec<u8> {
        let mut v = Vec::with_capacity(len);
        let mut x = seed;
        for _ in 0..len {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            v.push(x as u8);
        }
        v
    }

    #[test]
    fn block_roundtrip_varied_inputs() {
        let text = b"the quick brown fox jumps over the lazy dog. ".repeat(3000);
        // Fast FR-LZ (levels 1-4) and FR-X (levels 5-9) must both roundtrip.
        assert_eq!(roundtrip_block(&text, 3), text);
        assert_eq!(roundtrip_block(&text, 5), text);
        assert_eq!(roundtrip_block(&text, 9), text);
        let mut bytes = Vec::new();
        for i in 0..70_000u32 {
            bytes.push(((i.wrapping_mul(2654435761)) >> 24) as u8);
        }
        assert_eq!(roundtrip_block(&bytes, 9), bytes);
        assert_eq!(roundtrip_block(&[], 5), b"");
        assert_eq!(roundtrip_block(b"a", 5), b"a");
        assert_eq!(roundtrip_block(b"abcabcabcabcabcabc", 1), b"abcabcabcabcabcabc");
        assert_eq!(roundtrip_block(b"abcabcabcabcabcabc", 6), b"abcabcabcabcabcabc");
        // Large random-ish block hits stored fallback for all levels.
        let rnd = pseudo_random(300_000, 0x1234_5678_9abc_def0);
        assert_eq!(roundtrip_block(&rnd, 3), rnd);
        assert_eq!(roundtrip_block(&rnd, 5), rnd);
        assert_eq!(roundtrip_block(&rnd, 9), rnd);
        // Level 0 always stores.
        let p0 = compress_block(b"aaaaaaaaaaaaaaaaaaaaaaaa", 0);
        assert_eq!(p0[0], 0);
    }

    #[test]
    fn compression_ratio_and_overhead() {
        let text = b"FreeRAR custom compression test line 0123456789 abcdefghijklmnopqrstuvwxyz\n".repeat(4000);
        let frlz = compress_block(&text, 3);
        assert_eq!(frlz[0], 1, "level 3 should use FR-LZ");
        assert!(
            frlz.len() < text.len() / 4,
            "FR-LZ expected < 25% of raw, got {} from {}",
            frlz.len(),
            text.len()
        );
        let frx = compress_block(&text, 9);
        assert_eq!(frx[0], 2, "level 9 should use FR-X");
        assert!(
            frx.len() < text.len() / 100,
            "FR-X expected > 100:1 on repeated text, got {} from {}",
            frx.len(),
            text.len()
        );
        assert!(frx.len() < frlz.len());
        // Incompressible data must be stored with at most 9 bytes overhead.
        let rnd = pseudo_random(64 * 1024, 0xdead_beef_cafe_babe);
        let p = compress_block(&rnd, 9);
        assert_eq!(p[0], 0);
        assert_eq!(p.len(), 9 + rnd.len());
    }

    #[test]
    fn frx_long_range_window() {
        // Two identical 64 KiB chunks separated by 512 KiB of unrelated data:
        // only the 4 MiB FR-X window can match the second copy.
        let chunk = pseudo_random(64 * 1024, 0x0bad_f00d_1234_5678);
        let mut data = Vec::new();
        data.extend_from_slice(&chunk);
        data.extend_from_slice(&pseudo_random(512 * 1024, 0xfeed_face_cafe_beef));
        data.extend_from_slice(&chunk);
        let payload = compress_block(&data, 9);
        assert_eq!(payload[0], 2);
        assert!(
            payload.len() < 600 * 1024,
            "long-range duplicate should shrink, got {} from {}",
            payload.len(),
            data.len()
        );
        assert_eq!(decompress_block(&payload).unwrap(), data);
    }

    #[test]
    fn corrupt_block_rejected() {
        let text = b"hello hello hello hello hello world world world\n".repeat(200);
        for level in [3, 9] {
            let mut payload = compress_block(&text, level);
            assert_eq!(payload[0], if level >= 5 { 2 } else { 1 });
            let last = payload.len() - 1;
            payload[last] ^= 0xff;
            let _ = decompress_block(&payload);
            let trunc = &payload[..payload.len() / 2];
            assert!(decompress_block(trunc).is_err());
        }
        assert!(decompress_block(&[9, 0, 0, 0, 0, 0, 0, 0, 0]).is_err());
    }

    #[test]
    fn container_roundtrip() {
        let dir = temp_dir("roundtrip");
        let out = dir.join("test.fr");
        let items = vec![
            CreateItem { name: "folder/".into(), source: CreateSource::Dir, mode: 0o755, mtime: 1_700_000_000, size: 0 },
            CreateItem { name: "folder/hello.txt".into(), source: CreateSource::Synthetic(b"hello fr archive\n".repeat(50)), mode: 0o644, mtime: 1_700_000_001, size: 850 },
            CreateItem { name: "folder/héllo 世界.txt".into(), source: CreateSource::Synthetic("unicode content\n".as_bytes().to_vec()), mode: 0o644, mtime: 1_700_000_002, size: 16 },
            CreateItem { name: "folder/link".into(), source: CreateSource::Symlink("hello.txt".into()), mode: 0o777, mtime: 1_700_000_003, size: 0 },
            CreateItem { name: "folder/empty.bin".into(), source: CreateSource::Synthetic(Vec::new()), mode: 0o644, mtime: 1_700_000_004, size: 0 },
        ];
        let opts = CreateOptions { format: FormatId::Fr, level: 6, follow_symlinks: false, excludes: Vec::new(), password: None, crypto: WriteCrypto::None };
        let res = create_fr(out.to_str().unwrap(), &items, &opts, &OpContext::default()).unwrap();
        assert!(res.ok);
        assert!(looks_like_fr(&out));
        let raw = fs::read(&out).unwrap();
        assert_eq!(&raw[..8], MAGIC);
        assert_eq!(fs::metadata(&out).unwrap().len() as usize, raw.len());
        // Compressed archive should be much smaller than the uncompressed text.
        assert!(raw.len() < 520, "archive unexpectedly large: {} bytes", raw.len());
        let arch = read_archive(&out).unwrap();
        let names: Vec<&str> = arch.entries.iter().map(|e| e.name.as_str()).collect();
        assert_eq!(names, vec!["folder", "folder/hello.txt", "folder/héllo 世界.txt", "folder/link", "folder/empty.bin"]);
        let list = list_result(&arch);
        assert!(list.ok);
        assert_eq!(list.entries[0].mode & 0o170000, 0o040000);
        let hello = &arch.entries[1];
        let mut data = Vec::new();
        let (n, verified) = stream_entry(&out, hello, None, &mut |d| {
            data.extend_from_slice(d);
            true
        })
        .unwrap();
        assert!(verified);
        assert_eq!(n, 850);
        assert_eq!(data, b"hello fr archive\n".repeat(50));
        let uni = &arch.entries[2];
        let mut ud = Vec::new();
        let (_, v) = stream_entry(&out, uni, None, &mut |d| { ud.extend_from_slice(d); true }).unwrap();
        assert!(v);
        assert_eq!(ud, b"unicode content\n");
        let empty = &arch.entries[4];
        let (n0, v0) = stream_entry(&out, empty, None, &mut |_| true).unwrap();
        assert_eq!((n0, v0), (0, true));
        // Preview truncation.
        let mut part = Vec::new();
        let (pn, pv) = stream_entry(&out, hello, Some(10), &mut |d| { part.extend_from_slice(d); true }).unwrap();
        assert_eq!(pn, 10);
        assert!(!pv);
        assert_eq!(part, b"hello fr a");
        // Corrupt a payload byte and expect CRC/compression failure.
        let mut bad = raw.clone();
        let mid = (HEADER_SIZE as usize + 20).min(bad.len() - 1);
        bad[mid] ^= 0xff;
        let bad_path = dir.join("bad.fr");
        fs::write(&bad_path, &bad).unwrap();
        let mut failed = false;
        if let Ok(arch2) = read_archive(&bad_path) {
            if let Some(e) = arch2.entries.iter().find(|e| e.kind == FrKind::File && e.size > 0) {
                if stream_entry(&bad_path, e, None, &mut |_| true).is_err() {
                    failed = true;
                }
            }
        }
        assert!(failed, "corrupted archive payload must be rejected");
        // Truncated archive rejected.
        let bad_path2 = dir.join("trunc.fr");
        fs::write(&bad_path2, &raw[..raw.len() / 2]).unwrap();
        let trunc_ok = read_archive(&bad_path2)
            .map(|a| a.entries.iter().all(|e| stream_entry(&bad_path2, e, None, &mut |_| true).is_ok()))
            .unwrap_or(false);
        assert!(!trunc_ok);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn tolerance_for_bad_headers() {
        assert!(read_archive(Path::new("/definitely/not/a/file")).is_err());
        let dir = temp_dir("badheader");
        let p = dir.join("x.fr");
        fs::write(&p, b"FREERAR\x01short").unwrap();
        assert!(read_archive(&p).is_err());
        let mut v = vec![0u8; 32];
        v[..8].copy_from_slice(MAGIC);
        v[16..24].copy_from_slice(&99u64.to_le_bytes());
        v[24..32].copy_from_slice(&5u64.to_le_bytes());
        fs::write(&p, &v).unwrap();
        assert!(read_archive(&p).is_err());
        let _ = fs::remove_dir_all(&dir);
    }
}
