// FreeRAR core — native XAR (eXtensible ARchiver) reader/writer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// libarchive 3.7.x (as shipped by Ubuntu 24.04 and Debian 12) misreads entry
// sizes when extracting multi-file XAR archives. XAR is small and simple, so
// FreeRAR handles it natively: no dependence on the linked libarchive version
// or on libxml2 for XAR support.

use std::collections::HashMap;
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::Path;
use std::time::{SystemTime, UNIX_EPOCH};

use base64::Engine as _;
use flate2::read::ZlibDecoder;
use flate2::write::ZlibEncoder;
use flate2::Compression;
use sha1::Sha1;
use sha2::{Digest, Sha256, Sha512};

use crate::entry::Entry;
use crate::error::{FreerarError, Result};
use crate::options::{
    CreateItem, CreateOptions, CreateSource, ListResult, ResultInfo,
};
use crate::progress::{OpContext, Progress};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum EntryKind {
    File,
    Dir,
    Symlink,
    Other,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Encoding {
    Raw,
    Zlib,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ChecksumAlg {
    None,
    Sha1,
    Md5,
    Sha256,
    Sha512,
}

impl ChecksumAlg {
    fn from_header(v: u32) -> Self {
        match v {
            1 => ChecksumAlg::Sha1,
            2 => ChecksumAlg::Md5,
            3 => ChecksumAlg::Sha256,
            4 => ChecksumAlg::Sha512,
            _ => ChecksumAlg::None,
        }
    }
    fn from_style(style: &str) -> Self {
        match style.trim().to_ascii_lowercase().as_str() {
            "sha1" | "sha-1" => ChecksumAlg::Sha1,
            "md5" => ChecksumAlg::Md5,
            "sha256" | "sha-256" => ChecksumAlg::Sha256,
            "sha512" | "sha-512" => ChecksumAlg::Sha512,
            _ => ChecksumAlg::None,
        }
    }
}

#[derive(Debug, Clone)]
pub struct XarEntry {
    pub name: String,
    pub kind: EntryKind,
    /// Uncompressed size reported in the TOC.
    pub size: u64,
    /// Permission bits only (e.g. 0o755).
    pub mode: u32,
    pub mtime: i64,
    pub link: String,
    pub has_data: bool,
    /// Offset of the stored bytes relative to the start of the heap.
    pub data_offset: u64,
    /// Stored (possibly compressed) length.
    pub data_len: u64,
    pub encoding: Encoding,
    pub archived_checksum: Option<(ChecksumAlg, Vec<u8>)>,
    pub extracted_checksum: Option<(ChecksumAlg, Vec<u8>)>,
}

#[derive(Debug, Clone)]
pub struct XarArchive {
    pub entries: Vec<XarEntry>,
    /// Uncompressed TOC size (bytes).
    pub toc_size: u64,
    /// Absolute file offset where the heap begins.
    pub heap_offset: u64,
}

pub fn looks_like_xar(path: &Path) -> bool {
    let Ok(mut f) = File::open(path) else {
        return false;
    };
    let mut magic = [0u8; 4];
    f.read_exact(&mut magic).is_ok() && &magic == b"xar!"
}

// ---- checksums / hashing ---------------------------------------------------

enum Hasher {
    Sha1(Sha1),
    Sha256(Sha256),
    Sha512(Sha512),
}

impl Hasher {
    fn new(alg: ChecksumAlg) -> Option<Self> {
        match alg {
            ChecksumAlg::Sha1 => Some(Hasher::Sha1(Sha1::new())),
            ChecksumAlg::Sha256 => Some(Hasher::Sha256(Sha256::new())),
            ChecksumAlg::Sha512 => Some(Hasher::Sha512(Sha512::new())),
            _ => None,
        }
    }
    fn update(&mut self, data: &[u8]) {
        match self {
            Hasher::Sha1(h) => h.update(data),
            Hasher::Sha256(h) => h.update(data),
            Hasher::Sha512(h) => h.update(data),
        }
    }
    fn finish(self) -> Vec<u8> {
        match self {
            Hasher::Sha1(h) => h.finalize().to_vec(),
            Hasher::Sha256(h) => h.finalize().to_vec(),
            Hasher::Sha512(h) => h.finalize().to_vec(),
        }
    }
}

fn verify_checksum(alg: ChecksumAlg, data: &[u8], expected: &[u8]) -> Option<bool> {
    let mut h = Hasher::new(alg)?;
    h.update(data);
    Some(h.finish() == expected)
}

fn hex_encode(bytes: &[u8]) -> String {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    let mut s = String::with_capacity(bytes.len() * 2);
    for &b in bytes {
        s.push(HEX[(b >> 4) as usize] as char);
        s.push(HEX[(b & 0x0f) as usize] as char);
    }
    s
}

fn hex_val(c: u8) -> Option<u8> {
    match c {
        b'0'..=b'9' => Some(c - b'0'),
        b'a'..=b'f' => Some(c - b'a' + 10),
        b'A'..=b'F' => Some(c - b'A' + 10),
        _ => None,
    }
}

fn hex_decode(text: &str) -> Option<Vec<u8>> {
    let s: String = text.chars().filter(|c| !c.is_whitespace()).collect();
    if s.len() % 2 != 0 {
        return None;
    }
    let b = s.as_bytes();
    let mut out = Vec::with_capacity(b.len() / 2);
    let mut i = 0;
    while i < b.len() {
        let hi = hex_val(b[i])?;
        let lo = hex_val(b[i + 1])?;
        out.push((hi << 4) | lo);
        i += 2;
    }
    Some(out)
}

// ---- time helpers ----------------------------------------------------------

fn civil_from_days(z: i64) -> (i64, u32, u32) {
    let z = z + 719468;
    let era = if z >= 0 { z } else { z - 146096 } / 146097;
    let doe = (z - era * 146097) as u64;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    let y = yoe as i64 + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = (doy - (153 * mp + 2) / 5 + 1) as u32;
    let m = if mp < 10 { mp + 3 } else { mp - 9 } as u32;
    (y + if m <= 2 { 1 } else { 0 }, m, d)
}

fn days_from_civil(y: i64, m: u32, d: u32) -> i64 {
    let y = if m <= 2 { y - 1 } else { y };
    let era = if y >= 0 { y } else { y - 399 } / 400;
    let yoe = (y - era * 400) as u64;
    let mp = if m > 2 { m - 3 } else { m + 9 } as u64;
    let doy = (153 * mp + 2) / 5 + d as u64 - 1;
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    era * 146097 + doe as i64 - 719468
}

fn format_iso_time(t: i64) -> String {
    let days = t.div_euclid(86400);
    let secs = t.rem_euclid(86400);
    let (y, m, d) = civil_from_days(days);
    format!(
        "{:04}-{:02}-{:02}T{:02}:{:02}:{:02}Z",
        y,
        m,
        d,
        secs / 3600,
        (secs % 3600) / 60,
        secs % 60
    )
}

fn parse_iso_time(text: &str) -> i64 {
    let s = text.trim();
    let b = s.as_bytes();
    if b.len() < 19 {
        return 0;
    }
    let digits = |start: usize, len: usize| -> Option<i64> {
        if start + len > b.len() {
            return None;
        }
        let part = &b[start..start + len];
        if !part.iter().all(|c| c.is_ascii_digit()) {
            return None;
        }
        std::str::from_utf8(part).ok()?.parse::<i64>().ok()
    };
    let (Some(y), Some(mo), Some(d)) = (digits(0, 4), digits(5, 2), digits(8, 2)) else {
        return 0;
    };
    let (Some(h), Some(mi), Some(se)) = (digits(11, 2), digits(14, 2), digits(17, 2)) else {
        return 0;
    };
    if !(1..=12).contains(&mo) || !(1..=31).contains(&d) || h > 23 || mi > 59 || se > 60 {
        return 0;
    }
    let mut t = days_from_civil(y, mo as u32, d as u32) * 86400 + h * 3600 + mi * 60 + se;
    let mut r = &s[19..];
    if let Some(after) = r.strip_prefix('.') {
        let end = after.find(|c: char| !c.is_ascii_digit()).unwrap_or(after.len());
        r = &after[end..];
    }
    if r.starts_with('+') || r.starts_with('-') {
        let sign = if r.starts_with('+') { 1 } else { -1 };
        let tz = &r[1..];
        let mut parts = tz.split(':');
        let th: i64 = parts.next().and_then(|p| p.trim().parse().ok()).unwrap_or(0);
        let tm: i64 = parts.next().and_then(|p| p.parse().ok()).unwrap_or(0);
        t -= sign * (th * 3600 + tm * 60);
    }
    t.max(0)
}

// ---- minimal XML reader (just enough for XAR TOCs) -------------------------

#[derive(Debug, Clone)]
struct XmlNode {
    name: String,
    attrs: Vec<(String, String)>,
    text: String,
    children: Vec<XmlNode>,
}

fn strip_ns(name: &str) -> &str {
    name.rsplit(':').next().unwrap_or(name)
}

fn xml_unescape(s: &str) -> String {
    if !s.contains('&') {
        return s.to_string();
    }
    let mut out = String::with_capacity(s.len());
    let mut rest = s;
    while let Some(amp) = rest.find('&') {
        out.push_str(&rest[..amp]);
        let after = &rest[amp + 1..];
        let Some(semi) = after.find(';') else {
            out.push('&');
            rest = after;
            continue;
        };
        let ent = &after[..semi];
        let decoded = match ent {
            "amp" => Some('&'),
            "lt" => Some('<'),
            "gt" => Some('>'),
            "quot" => Some('"'),
            "apos" => Some('\''),
            _ => {
                if let Some(num) = ent.strip_prefix("#x").or_else(|| ent.strip_prefix("#X")) {
                    u32::from_str_radix(num, 16).ok().and_then(char::from_u32)
                } else if let Some(num) = ent.strip_prefix('#') {
                    num.parse::<u32>().ok().and_then(char::from_u32)
                } else {
                    None
                }
            }
        };
        match decoded {
            Some(c) => {
                out.push(c);
                rest = &after[semi + 1..];
            }
            None => {
                out.push('&');
                rest = after;
            }
        }
    }
    out.push_str(rest);
    out
}

fn xml_escape(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for c in s.chars() {
        match c {
            '&' => out.push_str("&amp;"),
            '<' => out.push_str("&lt;"),
            '>' => out.push_str("&gt;"),
            '"' => out.push_str("&quot;"),
            '\'' => out.push_str("&apos;"),
            _ => out.push(c),
        }
    }
    out
}

fn find_from(s: &str, from: usize, pat: &str) -> Option<usize> {
    s.get(from..)?.find(pat).map(|i| i + from)
}

fn find_xml_tag_end(s: &str, from: usize) -> Option<usize> {
    let b = s.as_bytes();
    let mut quote: Option<u8> = None;
    let mut i = from;
    while i < b.len() {
        let c = b[i];
        match quote {
            Some(q) => {
                if c == q {
                    quote = None;
                }
            }
            None => match c {
                b'"' | b'\'' => quote = Some(c),
                b'>' => return Some(i),
                _ => {}
            },
        }
        i += 1;
    }
    None
}

fn parse_tag(inner: &str) -> std::result::Result<(String, Vec<(String, String)>), String> {
    let b = inner.as_bytes();
    let mut i = 0;
    while i < b.len() && !b[i].is_ascii_whitespace() {
        i += 1;
    }
    let name = inner[..i].to_string();
    if name.is_empty() {
        return Err("empty tag name".into());
    }
    let mut attrs = Vec::new();
    while i < b.len() {
        while i < b.len() && b[i].is_ascii_whitespace() {
            i += 1;
        }
        if i >= b.len() {
            break;
        }
        let start = i;
        while i < b.len() && !b[i].is_ascii_whitespace() && b[i] != b'=' {
            i += 1;
        }
        let aname = inner[start..i].to_string();
        while i < b.len() && b[i].is_ascii_whitespace() {
            i += 1;
        }
        if i < b.len() && b[i] == b'=' {
            i += 1;
            while i < b.len() && b[i].is_ascii_whitespace() {
                i += 1;
            }
            if i >= b.len() {
                return Err("missing attribute value".into());
            }
            let quote = b[i];
            if quote != b'"' && quote != b'\'' {
                return Err("unquoted attribute value".into());
            }
            i += 1;
            let vstart = i;
            while i < b.len() && b[i] != quote {
                i += 1;
            }
            if i >= b.len() {
                return Err("unterminated attribute value".into());
            }
            let val = xml_unescape(&inner[vstart..i]);
            i += 1;
            attrs.push((strip_ns(&aname).to_string(), val));
        } else if !aname.is_empty() {
            attrs.push((strip_ns(&aname).to_string(), String::new()));
        }
    }
    Ok((strip_ns(&name).to_string(), attrs))
}

fn parse_xml(xml: &str) -> std::result::Result<XmlNode, String> {
    let b = xml.as_bytes();
    let mut i = 0usize;
    let mut stack: Vec<XmlNode> = Vec::new();
    let mut root: Option<XmlNode> = None;
    let attach = |node: XmlNode, stack: &mut Vec<XmlNode>, root: &mut Option<XmlNode>| -> std::result::Result<(), String> {
        if let Some(parent) = stack.last_mut() {
            parent.children.push(node);
        } else if root.is_none() {
            *root = Some(node);
        } else {
            return Err("multiple root elements".into());
        }
        Ok(())
    };
    while i < b.len() {
        if b[i] == b'<' {
            if xml[i..].starts_with("<?") {
                i = find_from(xml, i + 2, "?>").ok_or("unterminated processing instruction")? + 2;
            } else if xml[i..].starts_with("<!--") {
                i = find_from(xml, i + 4, "-->").ok_or("unterminated comment")? + 3;
            } else if xml[i..].starts_with("<![CDATA[") {
                let end = find_from(xml, i + 9, "]]>").ok_or("unterminated CDATA")?;
                if let Some(top) = stack.last_mut() {
                    top.text.push_str(&xml[i + 9..end]);
                }
                i = end + 3;
            } else if xml[i..].starts_with("<!") {
                let mut depth = 0i32;
                let mut j = i + 2;
                while j < b.len() {
                    match b[j] {
                        b'<' => depth += 1,
                        b'>' => {
                            if depth == 0 {
                                break;
                            }
                            depth -= 1;
                        }
                        _ => {}
                    }
                    j += 1;
                }
                i = (j + 1).min(b.len());
            } else if xml[i..].starts_with("</") {
                let end = find_from(xml, i + 2, ">").ok_or("unterminated end tag")?;
                let name = strip_ns(xml[i + 2..end].trim()).to_string();
                let node = stack.pop().ok_or_else(|| "unexpected closing tag".to_string())?;
                if node.name != name {
                    return Err(format!("mismatched closing tag </{name}> for <{}>", node.name));
                }
                attach(node, &mut stack, &mut root)?;
                i = end + 1;
            } else {
                let end = find_xml_tag_end(xml, i + 1).ok_or("unterminated tag")?;
                let mut inner = &xml[i + 1..end];
                let self_closing = inner.trim_end().ends_with('/');
                if self_closing {
                    inner = inner.trim_end();
                    inner = &inner[..inner.len() - 1];
                }
                let (name, attrs) = parse_tag(inner)?;
                let node = XmlNode { name, attrs, text: String::new(), children: Vec::new() };
                if self_closing {
                    attach(node, &mut stack, &mut root)?;
                } else {
                    stack.push(node);
                }
                i = end + 1;
            }
        } else {
            let next = find_from(xml, i, "<").unwrap_or(b.len());
            if let Some(top) = stack.last_mut() {
                top.text.push_str(&xml_unescape(&xml[i..next]));
            }
            i = next;
        }
    }
    if !stack.is_empty() {
        return Err("unclosed XML element".into());
    }
    root.ok_or_else(|| "empty XML document".to_string())
}

fn child<'a>(node: &'a XmlNode, name: &str) -> Option<&'a XmlNode> {
    node.children.iter().find(|c| c.name == name)
}

fn attr<'a>(node: &'a XmlNode, name: &str) -> Option<&'a str> {
    node.attrs.iter().find(|(k, _)| k == name).map(|(_, v)| v.as_str())
}

fn child_text(node: &XmlNode, name: &str) -> Option<String> {
    child(node, name).map(|c| c.text.clone())
}

fn parse_u64_text(node: &XmlNode, name: &str) -> Option<u64> {
    child_text(node, name).and_then(|s| s.trim().parse::<u64>().ok())
}

fn parse_checksum_node(node: &XmlNode) -> Option<(ChecksumAlg, Vec<u8>)> {
    let alg = ChecksumAlg::from_style(attr(node, "style").unwrap_or(""));
    let bytes = hex_decode(&node.text)?;
    if bytes.is_empty() {
        None
    } else {
        Some((alg, bytes))
    }
}

// ---- reading ---------------------------------------------------------------

fn be_u16(b: &[u8]) -> u16 {
    u16::from_be_bytes([b[0], b[1]])
}
fn be_u32(b: &[u8]) -> u32 {
    u32::from_be_bytes([b[0], b[1], b[2], b[3]])
}
fn be_u64(b: &[u8]) -> u64 {
    u64::from_be_bytes([b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]])
}

fn parse_file_data(
    node: &XmlNode,
) -> Result<(bool, u64, u64, u64, Encoding, Option<(ChecksumAlg, Vec<u8>)>, Option<(ChecksumAlg, Vec<u8>)>)> {
    let Some(d) = child(node, "data") else {
        return Ok((false, 0, 0, 0, Encoding::Raw, None, None));
    };
    let data_len = parse_u64_text(d, "length").unwrap_or(0);
    let data_offset = parse_u64_text(d, "offset").unwrap_or(0);
    let size = parse_u64_text(d, "size").unwrap_or(data_len);
    let encoding = match child(d, "encoding").and_then(|e| attr(e, "style")) {
        Some(style) => {
            let s = style.trim().to_ascii_lowercase();
            if s.is_empty() || s == "application/octet-stream" {
                Encoding::Raw
            } else if s == "application/x-gzip" || s == "application/gzip" || s == "application/zlib" {
                Encoding::Zlib
            } else {
                return Err(FreerarError::unsupported(format!("unsupported XAR encoding: {s}")));
            }
        }
        None => Encoding::Raw,
    };
    let archived = child(d, "archived-checksum").and_then(parse_checksum_node);
    let extracted = child(d, "extracted-checksum").and_then(parse_checksum_node);
    Ok((true, data_offset, data_len, size, encoding, archived, extracted))
}

fn collect_files(node: &XmlNode, parent: &str, out: &mut Vec<XarEntry>) -> Result<()> {
    let Some(name_node) = child(node, "name") else {
        return Ok(());
    };
    let raw_name = if attr(name_node, "enctype")
        .map(|v| v.trim().eq_ignore_ascii_case("base64"))
        .unwrap_or(false)
    {
        let cleaned: String = name_node.text.split_whitespace().collect();
        let bytes = base64::engine::general_purpose::STANDARD
            .decode(cleaned.as_bytes())
            .map_err(|_| FreerarError::corrupt("XAR entry name is not valid base64"))?;
        String::from_utf8_lossy(&bytes).into_owned()
    } else {
        name_node.text.clone()
    };
    let name = raw_name.replace('\\', "/");
    let name = name.trim_matches('/');
    if name.is_empty() {
        for c in &node.children {
            if c.name == "file" {
                collect_files(c, parent, out)?;
            }
        }
        return Ok(());
    }
    let full = if parent.is_empty() {
        name.to_string()
    } else {
        format!("{parent}/{name}")
    };
    let ty = child_text(node, "type")
        .unwrap_or_else(|| "file".into())
        .trim()
        .to_ascii_lowercase();
    let kind = match ty.as_str() {
        "directory" | "dir" => EntryKind::Dir,
        "symlink" => EntryKind::Symlink,
        "file" => EntryKind::File,
        _ => EntryKind::Other,
    };
    let mode = child_text(node, "mode")
        .and_then(|s| u32::from_str_radix(s.trim(), 8).ok())
        .map(|m| m & 0o7777)
        .unwrap_or(match kind {
            EntryKind::Dir => 0o755,
            EntryKind::Symlink => 0o777,
            _ => 0o644,
        });
    let mtime = child_text(node, "mtime")
        .or_else(|| child_text(node, "ctime"))
        .map(|s| parse_iso_time(&s))
        .unwrap_or(0);
    let link = child(node, "link").map(|n| n.text.clone()).unwrap_or_default();
    let (has_data, data_offset, data_len, size, encoding, archived_checksum, extracted_checksum) =
        parse_file_data(node)?;
    let size = if kind == EntryKind::File { size } else { 0 };
    out.push(XarEntry {
        name: full.clone(),
        kind,
        size,
        mode,
        mtime,
        link,
        has_data,
        data_offset,
        data_len,
        encoding,
        archived_checksum,
        extracted_checksum,
    });
    for c in &node.children {
        if c.name == "file" {
            collect_files(c, &full, out)?;
        }
    }
    Ok(())
}

pub fn read_archive(path: &Path) -> Result<XarArchive> {
    let mut f = File::open(path)
        .map_err(|e| FreerarError::general(format!("cannot open {}: {e}", path.display())))?;
    let mut head = [0u8; 28];
    f.read_exact(&mut head)
        .map_err(|_| FreerarError::unsupported("Not a XAR archive (file too short)"))?;
    if &head[0..4] != b"xar!" {
        return Err(FreerarError::unsupported("Not a XAR archive"));
    }
    let header_size = be_u16(&head[4..6]) as u64;
    let version = be_u16(&head[6..8]);
    if header_size < 28 || header_size > 4096 {
        return Err(FreerarError::corrupt("XAR header size is invalid"));
    }
    if version != 1 {
        return Err(FreerarError::unsupported(format!("unsupported XAR version {version}")));
    }
    let toc_comp = be_u64(&head[8..16]);
    let toc_uncomp = be_u64(&head[16..24]);
    let header_alg = ChecksumAlg::from_header(be_u32(&head[24..28]));
    let file_len = f.metadata().map(|m| m.len()).unwrap_or(0);
    if toc_comp > 64 * 1024 * 1024 || toc_uncomp > 256 * 1024 * 1024 {
        return Err(FreerarError::corrupt("XAR table of contents is too large"));
    }
    if toc_comp > file_len || header_size.saturating_add(toc_comp) > file_len {
        return Err(FreerarError::corrupt("XAR table of contents is truncated"));
    }
    let mut toc_compressed = vec![0u8; toc_comp as usize];
    f.seek(SeekFrom::Start(header_size))
        .map_err(|e| FreerarError::corrupt(format!("XAR seek failed: {e}")))?;
    f.read_exact(&mut toc_compressed)
        .map_err(|_| FreerarError::corrupt("XAR table of contents is truncated"))?;
    let mut toc_bytes = Vec::new();
    ZlibDecoder::new(&toc_compressed[..])
        .read_to_end(&mut toc_bytes)
        .map_err(|e| FreerarError::corrupt(format!("XAR table of contents is corrupt: {e}")))?;
    let toc_str = String::from_utf8_lossy(&toc_bytes).into_owned();
    let root = parse_xml(&toc_str)
        .map_err(|e| FreerarError::corrupt(format!("XAR table of contents is not valid XML: {e}")))?;
    let toc_node = child(&root, "toc")
        .ok_or_else(|| FreerarError::corrupt("XAR table of contents has no <toc> element"))?;
    let heap_offset = header_size + toc_comp;
    if let Some(cs) = child(toc_node, "checksum") {
        let style_alg = ChecksumAlg::from_style(attr(cs, "style").unwrap_or(""));
        let alg = if style_alg == ChecksumAlg::None { header_alg } else { style_alg };
        let off = parse_u64_text(cs, "offset").unwrap_or(0);
        let sz = parse_u64_text(cs, "size").unwrap_or(0);
        if sz > 0 && sz <= 1024 * 1024 && heap_offset.saturating_add(off).saturating_add(sz) <= file_len {
            let mut expected = vec![0u8; sz as usize];
            f.seek(SeekFrom::Start(heap_offset + off))
                .map_err(|e| FreerarError::corrupt(format!("XAR seek failed: {e}")))?;
            if f.read_exact(&mut expected).is_ok() {
                if let Some(ok) = verify_checksum(alg, &toc_compressed, &expected) {
                    if !ok {
                        return Err(FreerarError::corrupt("XAR table of contents checksum mismatch"));
                    }
                }
            }
        }
    }
    let mut entries = Vec::new();
    for c in &toc_node.children {
        if c.name == "file" {
            collect_files(c, "", &mut entries)?;
        }
    }
    Ok(XarArchive { entries, toc_size: toc_bytes.len() as u64, heap_offset })
}

/// Streams an entry's uncompressed bytes into `on_chunk` (return `false` to stop
/// early). Returns `(bytes_produced, verified)`: `verified` is true only when the
/// entry was read to the end and its size and extracted checksum matched.
pub fn stream_entry<F>(
    path: &Path,
    arch: &XarArchive,
    entry: &XarEntry,
    max_bytes: Option<u64>,
    on_chunk: &mut F,
) -> Result<(u64, bool)>
where
    F: FnMut(&[u8]) -> bool,
{
    if entry.kind != EntryKind::File || !entry.has_data {
        return Ok((0, true));
    }
    let mut f = File::open(path)
        .map_err(|e| FreerarError::general(format!("cannot open {}: {e}", path.display())))?;
    let abs = arch
        .heap_offset
        .checked_add(entry.data_offset)
        .ok_or_else(|| FreerarError::corrupt("XAR data offset overflow"))?;
    let file_len = f.metadata().map(|m| m.len()).unwrap_or(0);
    if abs > file_len || entry.data_len > file_len - abs {
        return Err(FreerarError::corrupt(format!(
            "XAR entry '{}' data is outside the archive",
            entry.name
        )));
    }
    f.seek(SeekFrom::Start(abs))
        .map_err(|e| FreerarError::corrupt(format!("XAR seek failed: {e}")))?;
    let limited = f.take(entry.data_len);
    let mut reader: Box<dyn Read> = match entry.encoding {
        Encoding::Raw => Box::new(limited),
        Encoding::Zlib => Box::new(ZlibDecoder::new(limited)),
    };
    let mut extracted_hasher = entry.extracted_checksum.as_ref().and_then(|(alg, _)| Hasher::new(*alg));
    let mut buf = vec![0u8; 64 * 1024];
    let mut produced: u64 = 0;
    let mut stopped = false;
    loop {
        if let Some(limit) = max_bytes {
            if produced >= limit {
                stopped = true;
                break;
            }
        }
        let n = reader.read(&mut buf).map_err(|e| {
            FreerarError::corrupt(format!("XAR entry '{}' is corrupt: {e}", entry.name))
        })?;
        if n == 0 {
            break;
        }
        let mut slice = &buf[..n];
        if let Some(limit) = max_bytes {
            let remaining = limit.saturating_sub(produced);
            if (slice.len() as u64) > remaining {
                slice = &slice[..remaining as usize];
            }
        }
        if let Some(h) = extracted_hasher.as_mut() {
            h.update(slice);
        }
        produced += slice.len() as u64;
        if !slice.is_empty() && !on_chunk(slice) {
            stopped = true;
            break;
        }
    }
    if stopped {
        return Ok((produced, false));
    }
    if produced != entry.size {
        return Err(FreerarError::corrupt(format!(
            "XAR entry '{}' size mismatch (expected {}, got {})",
            entry.name, entry.size, produced
        )));
    }
    if let (Some((alg, expected)), Some(hasher)) = (&entry.extracted_checksum, extracted_hasher) {
        if matches!(alg, ChecksumAlg::Sha1 | ChecksumAlg::Sha256 | ChecksumAlg::Sha512) {
            let computed = hasher.finish();
            if &computed != expected {
                return Err(FreerarError::corrupt(format!(
                    "XAR entry '{}' checksum mismatch",
                    entry.name
                )));
            }
        }
    }
    Ok((produced, true))
}

pub fn list_result(arch: &XarArchive) -> ListResult {
    let mut out = ListResult {
        ok: true,
        code: 0,
        error: String::new(),
        entries: Vec::new(),
        total_size: 0,
    };
    for e in &arch.entries {
        let mode = match e.kind {
            EntryKind::Dir => 0o040000 | e.mode,
            EntryKind::Symlink => 0o120000 | e.mode,
            _ => 0o100000 | e.mode,
        };
        let is_dir = e.kind == EntryKind::Dir;
        let is_symlink = e.kind == EntryKind::Symlink;
        let size = if e.kind == EntryKind::File { e.size as i64 } else { 0 };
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

// ---- writing ---------------------------------------------------------------

fn now_secs() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs() as i64)
        .unwrap_or(0)
}

struct BuildEntry {
    name: String,
    full: String,
    kind: EntryKind,
    mode: u32,
    mtime: i64,
    link: String,
    data_raw: Vec<u8>,
    data_stored: Vec<u8>,
    compressed: bool,
    data_offset: u64,
    cs_archived: Vec<u8>,
    cs_extracted: Vec<u8>,
    children: Vec<usize>,
}

fn normalize_parts(raw: &str) -> Vec<String> {
    raw.replace('\\', "/")
        .split('/')
        .filter(|p| !p.is_empty() && *p != ".")
        .map(|p| p.to_string())
        .collect()
}

fn write_file_xml(
    entries: &[BuildEntry],
    idx: usize,
    indent: usize,
    next_id: &mut u32,
    out: &mut String,
) {
    let e = &entries[idx];
    let pad = " ".repeat(indent);
    let inner = " ".repeat(indent + 1);
    let id = *next_id;
    *next_id += 1;
    out.push_str(&format!("{pad}<file id=\"{id}\">\n"));
    let ascii = e.name.bytes().all(|b| (0x20..=0x7e).contains(&b));
    if ascii {
        out.push_str(&format!("{inner}<name>{}</name>\n", xml_escape(&e.name)));
    } else {
        let b64 = base64::engine::general_purpose::STANDARD.encode(e.name.as_bytes());
        out.push_str(&format!("{inner}<name enctype=\"base64\">{b64}</name>\n"));
    }
    let ty = match e.kind {
        EntryKind::Dir => "directory",
        EntryKind::Symlink => "symlink",
        _ => "file",
    };
    out.push_str(&format!("{inner}<type>{ty}</type>\n"));
    if e.kind == EntryKind::Symlink {
        out.push_str(&format!(
            "{inner}<link type=\"broken\">{}</link>\n",
            xml_escape(&e.link)
        ));
    }
    out.push_str(&format!("{inner}<mode>{:04o}</mode>\n", e.mode & 0o7777));
    out.push_str(&format!("{inner}<uid>0</uid>\n{inner}<gid>0</gid>\n"));
    out.push_str(&format!("{inner}<mtime>{}</mtime>\n", format_iso_time(e.mtime)));
    if e.kind == EntryKind::File {
        let i2 = " ".repeat(indent + 2);
        out.push_str(&format!("{inner}<data>\n"));
        out.push_str(&format!("{i2}<length>{}</length>\n", e.data_stored.len()));
        out.push_str(&format!("{i2}<offset>{}</offset>\n", e.data_offset));
        out.push_str(&format!("{i2}<size>{}</size>\n", e.data_raw.len()));
        let enc = if e.compressed { "application/x-gzip" } else { "application/octet-stream" };
        out.push_str(&format!("{i2}<encoding style=\"{enc}\"/>\n"));
        out.push_str(&format!(
            "{i2}<archived-checksum style=\"sha1\">{}</archived-checksum>\n",
            hex_encode(&e.cs_archived)
        ));
        out.push_str(&format!(
            "{i2}<extracted-checksum style=\"sha1\">{}</extracted-checksum>\n",
            hex_encode(&e.cs_extracted)
        ));
        out.push_str(&format!("{inner}</data>\n"));
    }
    for &c in &e.children {
        write_file_xml(entries, c, indent + 1, next_id, out);
    }
    out.push_str(&format!("{pad}</file>\n"));
}

fn write_toc_xml(entries: &[BuildEntry], roots: &[usize], creation: i64) -> String {
    let mut s = String::new();
    s.push_str("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<xar>\n <toc>\n");
    s.push_str(&format!("  <creation-time>{}</creation-time>\n", format_iso_time(creation)));
    s.push_str("  <checksum style=\"sha1\">\n   <offset>0</offset>\n   <size>20</size>\n  </checksum>\n");
    let mut next_id = 1u32;
    for &r in roots {
        write_file_xml(entries, r, 2, &mut next_id, &mut s);
    }
    s.push_str(" </toc>\n</xar>\n");
    s
}

pub fn create_xar(
    archive_path: &str,
    items: &[CreateItem],
    opts: &CreateOptions,
    ctx: &OpContext,
) -> Result<ResultInfo> {
    if archive_path.is_empty() {
        return Err(FreerarError::general("no output archive path"));
    }
    let level = opts.level.clamp(0, 9);
    let now = now_secs();
    let mut entries: Vec<BuildEntry> = Vec::new();
    let mut index: HashMap<String, usize> = HashMap::new();
    let mut roots: Vec<usize> = Vec::new();

    let make_entry = |name: String, full: String, kind: EntryKind, mode: u32, mtime: i64, link: String, data_raw: Vec<u8>| BuildEntry {
        name,
        full,
        kind,
        mode,
        mtime,
        link,
        data_raw,
        data_stored: Vec::new(),
        compressed: false,
        data_offset: 0,
        cs_archived: Vec::new(),
        cs_extracted: Vec::new(),
        children: Vec::new(),
    };

    for it in items {
        let parts = normalize_parts(&it.name);
        if parts.is_empty() {
            continue;
        }
        // Create missing parent directories.
        let mut parent_full = String::new();
        for depth in 1..parts.len() {
            let parent_path = parts[..depth].join("/");
            if !index.contains_key(&parent_path) {
                let node = make_entry(
                    parts[depth - 1].clone(),
                    parent_path.clone(),
                    EntryKind::Dir,
                    0o755,
                    if it.mtime > 0 { it.mtime } else { now },
                    String::new(),
                    Vec::new(),
                );
                let idx = entries.len();
                entries.push(node);
                index.insert(parent_path.clone(), idx);
                if depth == 1 {
                    roots.push(idx);
                } else if let Some(&p) = index.get(&parent_full) {
                    entries[p].children.push(idx);
                }
            }
            parent_full = parent_path;
        }
        let full = parts.join("/");
        let base = parts.last().cloned().unwrap_or_default();
        let (kind, mode, mtime, link, data_raw) = match &it.source {
            CreateSource::Dir => (
                EntryKind::Dir,
                if it.mode & 0o777 == 0 { 0o755 } else { it.mode & 0o777 },
                it.mtime,
                String::new(),
                Vec::new(),
            ),
            CreateSource::Symlink(target) => (EntryKind::Symlink, 0o777, it.mtime, target.clone(), Vec::new()),
            CreateSource::File(p) => {
                let data = fs::read(p)
                    .map_err(|e| FreerarError::general(format!("cannot open {}: {e}", p.display())))?;
                (
                    EntryKind::File,
                    if it.mode & 0o777 == 0 { 0o644 } else { it.mode & 0o777 },
                    it.mtime,
                    String::new(),
                    data,
                )
            }
            CreateSource::Synthetic(d) => (
                EntryKind::File,
                0o644,
                if it.mtime > 0 { it.mtime } else { now },
                String::new(),
                d.clone(),
            ),
        };
        let mtime = if mtime > 0 { mtime } else { now };
        if let Some(&existing) = index.get(&full) {
            let e = &mut entries[existing];
            e.kind = kind;
            e.mode = mode;
            e.mtime = mtime;
            e.link = link;
            e.data_raw = data_raw;
            continue;
        }
        let node = make_entry(base, full.clone(), kind, mode, mtime, link, data_raw);
        let idx = entries.len();
        entries.push(node);
        index.insert(full, idx);
        if parts.len() == 1 {
            roots.push(idx);
        } else {
            let parent_path = parts[..parts.len() - 1].join("/");
            if let Some(&p) = index.get(&parent_path) {
                entries[p].children.push(idx);
            }
        }
    }

    // Pre-order list so heap offsets and progress follow the TOC order.
    let mut order: Vec<usize> = Vec::new();
    fn push_preorder(entries: &[BuildEntry], idx: usize, order: &mut Vec<usize>) {
        order.push(idx);
        for &c in &entries[idx].children {
            push_preorder(entries, c, order);
        }
    }
    for &r in &roots {
        push_preorder(&entries, r, &mut order);
    }

    let total_entries = order.len() as u32;
    let total_bytes: u64 = order
        .iter()
        .filter(|&&i| entries[i].kind == EntryKind::File)
        .map(|&i| entries[i].data_raw.len() as u64)
        .sum();

    // Heap: first 20 bytes are the SHA-1 of the uncompressed TOC (filled below).
    let mut heap: Vec<u8> = vec![0u8; 20];
    let mut bytes_done: u64 = 0;
    let mut idx_n: u32 = 0;
    for &i in &order {
        idx_n += 1;
        if entries[i].kind == EntryKind::File {
            let raw = std::mem::take(&mut entries[i].data_raw);
            let (stored, compressed) = if level == 0 {
                (raw.clone(), false)
            } else {
                let mut enc = ZlibEncoder::new(Vec::new(), Compression::new(level as u32));
                enc.write_all(&raw)
                    .map_err(|e| FreerarError::general(format!("compression error: {e}")))?;
                let bytes = enc
                    .finish()
                    .map_err(|e| FreerarError::general(format!("compression error: {e}")))?;
                (bytes, true)
            };
            let cs_extracted = Sha1::digest(&raw).to_vec();
            let cs_archived = Sha1::digest(&stored).to_vec();
            entries[i].data_offset = heap.len() as u64;
            heap.extend_from_slice(&stored);
            entries[i].data_stored = stored;
            entries[i].compressed = compressed;
            entries[i].cs_extracted = cs_extracted;
            entries[i].cs_archived = cs_archived;
            bytes_done += raw.len() as u64;
            entries[i].data_raw = raw;
        }
        let current = entries[i].full.clone();
        ctx.emit(Progress {
            entry_index: idx_n,
            entry_count: total_entries,
            bytes_done,
            bytes_total: total_bytes.max(bytes_done),
            current,
        });
        if ctx.cancelled() {
            return Err(FreerarError::general("Cancelled"));
        }
    }

    let toc_xml = write_toc_xml(&entries, &roots, now);
    let mut toc_enc = ZlibEncoder::new(Vec::new(), Compression::new(9));
    toc_enc
        .write_all(toc_xml.as_bytes())
        .map_err(|e| FreerarError::general(format!("compression error: {e}")))?;
    let toc_compressed = toc_enc
        .finish()
        .map_err(|e| FreerarError::general(format!("compression error: {e}")))?;
    // The heap checksum is the SHA-1 of the stored (compressed) TOC bytes.
    let toc_sha1 = Sha1::digest(&toc_compressed);
    heap[..20].copy_from_slice(&toc_sha1);

    let mut out_bytes = Vec::with_capacity(28 + toc_compressed.len() + heap.len());
    out_bytes.extend_from_slice(b"xar!");
    out_bytes.extend_from_slice(&28u16.to_be_bytes());
    out_bytes.extend_from_slice(&1u16.to_be_bytes());
    out_bytes.extend_from_slice(&(toc_compressed.len() as u64).to_be_bytes());
    out_bytes.extend_from_slice(&(toc_xml.len() as u64).to_be_bytes());
    out_bytes.extend_from_slice(&1u32.to_be_bytes()); // SHA-1 TOC checksum
    out_bytes.extend_from_slice(&toc_compressed);
    out_bytes.extend_from_slice(&heap);

    let ticks = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_nanos())
        .unwrap_or(0);
    let tmp_path = format!("{archive_path}.part-{ticks}");
    let tmp_fs = Path::new(&tmp_path);
    let out_path = Path::new(archive_path);
    if let Err(e) = fs::write(tmp_fs, &out_bytes) {
        let _ = fs::remove_file(tmp_fs);
        return Err(FreerarError::general(format!("error writing archive: {e}")));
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
        let dir = base.join(format!("freerar-xar-{tag}-{}-{uniq}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn time_roundtrip() {
        let t = 1_700_000_000i64;
        let s = format_iso_time(t);
        assert_eq!(parse_iso_time(&s), t);
        assert_eq!(parse_iso_time("1980-01-01T00:00:00Z"), 315532800);
    }

    #[test]
    fn create_and_read_roundtrip() {
        let dir = temp_dir("roundtrip");
        let out = dir.join("test.xar");
        let items = vec![
            CreateItem { name: "folder/".into(), source: CreateSource::Dir, mode: 0o755, mtime: 1_700_000_000, size: 0 },
            CreateItem { name: "folder/hello.txt".into(), source: CreateSource::Synthetic(b"hello xar\n".to_vec()), mode: 0o644, mtime: 1_700_000_001, size: 10 },
            CreateItem { name: "folder/héllo 世界.txt".into(), source: CreateSource::Synthetic("unicode\n".as_bytes().to_vec()), mode: 0o644, mtime: 1_700_000_002, size: 8 },
            CreateItem { name: "folder/link".into(), source: CreateSource::Symlink("hello.txt".into()), mode: 0o777, mtime: 1_700_000_003, size: 0 },
        ];
        let opts = CreateOptions { format: FormatId::Xar, level: 6, follow_symlinks: false, excludes: Vec::new(), password: None, crypto: WriteCrypto::None };
        let ctx = OpContext::default();
        let res = create_xar(out.to_str().unwrap(), &items, &opts, &ctx).unwrap();
        assert!(res.ok);
        assert_eq!(res.entries, 4);
        assert!(looks_like_xar(&out));
        let arch = read_archive(&out).unwrap();
        let names: Vec<&str> = arch.entries.iter().map(|e| e.name.as_str()).collect();
        assert_eq!(names, vec!["folder", "folder/hello.txt", "folder/héllo 世界.txt", "folder/link"]);
        assert_eq!(arch.entries[0].kind, EntryKind::Dir);
        assert_eq!(arch.entries[0].mode, 0o755);
        assert_eq!(arch.entries[3].kind, EntryKind::Symlink);
        assert_eq!(arch.entries[3].link, "hello.txt");
        let hello = &arch.entries[1];
        let mut data = Vec::new();
        let (n, verified) = stream_entry(&out, &arch, hello, None, &mut |d| {
            data.extend_from_slice(d);
            true
        })
        .unwrap();
        assert!(verified);
        assert_eq!(n, 10);
        assert_eq!(data, b"hello xar\n");
        let list = list_result(&arch);
        assert!(list.ok);
        assert_eq!(list.total_size, 18);
        assert_eq!(list.entries[0].mode & 0o170000, 0o040000);
        // Flipping a data byte must be caught by the zlib/checksum verification.
        let mut bad = fs::read(&out).unwrap();
        let last = bad.len() - 1;
        bad[last] ^= 0xff;
        let bad_path = dir.join("bad.xar");
        fs::write(&bad_path, &bad).unwrap();
        let uni = &arch.entries[2];
        assert!(stream_entry(&bad_path, &arch, uni, None, &mut |_| true).is_err());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn xml_roundtrip_special_chars() {
        let raw = "a & b <c> \"d\" 'e'";
        let esc = xml_escape(raw);
        let doc = format!("<r><x a=\"1\">{esc}</x></r>");
        let root = parse_xml(&doc).unwrap();
        assert_eq!(root.name, "r");
        assert_eq!(child(&root, "x").unwrap().text, raw);
        assert_eq!(attr(child(&root, "x").unwrap(), "a"), Some("1"));
    }
}
