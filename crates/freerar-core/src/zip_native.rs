// FreeRAR core — native ZIP engine: ZIP64, AES-128/192/256 (AE-1/AE-2), ZipCrypto
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Safe Rust port of the cross-validated C++ engine. libarchive can list encrypted
// ZIP entries but neither decrypts nor creates them, so this module owns:
//   * central directory parsing (incl. ZIP64 and AES extra field 0x9901)
//   * extraction of store (0) and deflate (8) entries with decryption
//   * creation of encrypted (AES-256 AE-2 / ZipCrypto) ZIP and JAR archives

use std::fs::{File, OpenOptions};
use std::io::{BufReader, BufWriter, Read, Seek, SeekFrom, Write};
use std::path::Path;

use aes::cipher::generic_array::GenericArray;
use aes::cipher::{BlockEncrypt, KeyInit};
use aes::{Aes128, Aes192, Aes256};
use flate2::write::DeflateEncoder;
use flate2::{Compression, Decompress, FlushDecompress, Status as ZStatus};
use hmac::{Hmac, Mac};
use rand::RngCore;
use sha1::Sha1;

type HmacSha1 = Hmac<Sha1>;

const SIG_LOCAL: u32 = 0x0403_4b50;
const SIG_CENTRAL: u32 = 0x0201_4b50;
const SIG_EOCD: u32 = 0x0605_4b50;
const SIG_ZIP64_EOCD: u32 = 0x0606_4b50;
const SIG_ZIP64_LOCATOR: u32 = 0x0706_4b50;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Status {
    Ok,
    BadPassword,
    Corrupt,
    Unsupported,
    IoError,
    Cancelled,
}

impl Status {
    pub fn message(self, detail: &str) -> String {
        if detail.is_empty() {
            match self {
                Status::Ok => String::new(),
                Status::BadPassword => "Wrong password or password required".into(),
                Status::Corrupt => "Corrupt archive".into(),
                Status::Unsupported => "Unsupported ZIP feature".into(),
                Status::IoError => "I/O error".into(),
                Status::Cancelled => "Cancelled".into(),
            }
        } else {
            detail.to_owned()
        }
    }
}

#[derive(Debug, Clone, Default)]
pub struct Entry {
    pub name: String,
    pub flags: u16,
    pub method: u16, // actual compression method (AES resolved)
    pub dos_time: u16,
    pub dos_date: u16,
    pub crc: u32,
    pub comp_size: u64, // includes encryption overhead
    pub uncomp_size: u64,
    pub local_offset: u64,
    pub external_attrs: u32,
    pub version_made: u16,
    pub version_needed: u16,
    pub encrypted: bool,
    pub aes: bool,
    pub aes_strength: u8, // 1=128, 2=192, 3=256
    pub aes_version: u16, // 1=AE-1, 2=AE-2
    pub zip64: bool,
}

impl Entry {
    pub fn unix_mode(&self) -> u32 {
        (self.external_attrs >> 16) & 0xFFFF
    }
    pub fn is_dir(&self) -> bool {
        if self.name.ends_with('/') {
            return true;
        }
        (self.version_made >> 8) == 3 && (self.unix_mode() & 0o170000) == 0o040000
    }
    pub fn is_symlink(&self) -> bool {
        (self.version_made >> 8) == 3 && (self.unix_mode() & 0o170000) == 0o120000
    }
}

#[inline]
fn rd16(p: &[u8]) -> u16 {
    u16::from_le_bytes([p[0], p[1]])
}
#[inline]
fn rd32(p: &[u8]) -> u32 {
    u32::from_le_bytes([p[0], p[1], p[2], p[3]])
}
#[inline]
fn rd64(p: &[u8]) -> u64 {
    let mut b = [0u8; 8];
    b.copy_from_slice(&p[..8]);
    u64::from_le_bytes(b)
}

const CP437: [u16; 128] = [
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF,
    0x00EE, 0x00EC, 0x00C4, 0x00C5, 0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
    0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192, 0x00E1, 0x00ED, 0x00F3, 0x00FA,
    0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557,
    0x255D, 0x255C, 0x255B, 0x2510, 0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559,
    0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4,
    0x221E, 0x03C6, 0x03B5, 0x2229, 0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
];

fn decode_name(bytes: &[u8], utf8: bool) -> String {
    if utf8 {
        return String::from_utf8_lossy(bytes).into_owned();
    }
    let mut out = String::with_capacity(bytes.len() * 2);
    for &b in bytes {
        if b < 0x80 {
            out.push(b as char);
        } else {
            out.push(char::from_u32(CP437[(b - 0x80) as usize] as u32).unwrap_or('?'));
        }
    }
    out
}

pub fn looks_like_zip(path: &Path) -> bool {
    let Ok(mut f) = File::open(path) else { return false };
    let mut sig = [0u8; 4];
    if f.read_exact(&mut sig).is_err() {
        return false;
    }
    let s = rd32(&sig);
    s == SIG_LOCAL || s == SIG_EOCD || s == 0x0807_4b50
}

/// FIPS-197 AES-256 block encryption self-test plus RFC 6070 PBKDF2 vector.
pub fn aes_self_test() -> bool {
    let mut key = [0u8; 32];
    for (i, b) in key.iter_mut().enumerate() {
        *b = i as u8;
    }
    let mut block: [u8; 16] = [
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee,
        0xff,
    ];
    let cipher = Aes256::new(GenericArray::from_slice(&key));
    let mut ga = GenericArray::clone_from_slice(&block);
    cipher.encrypt_block(&mut ga);
    block.copy_from_slice(&ga);
    let expected: [u8; 16] = [
        0x8e, 0xa2, 0xb7, 0xca, 0x51, 0x67, 0x45, 0xbf, 0xea, 0xfc, 0x49, 0x90, 0x4b, 0x49, 0x60,
        0x89,
    ];
    if block != expected {
        return false;
    }
    // PBKDF2-HMAC-SHA1, P="password", S="salt", c=2, dkLen=20 (RFC 6070).
    let mut out = [0u8; 20];
    pbkdf2_sha1(b"password", b"salt", 2, &mut out);
    let exp2: [u8; 20] = [
        0xea, 0x6c, 0x01, 0x4d, 0xc7, 0x2d, 0x6f, 0x8c, 0xcd, 0x1e, 0xd9, 0x2a, 0xce, 0x1d, 0x41,
        0xf0, 0xd8, 0xde, 0x89, 0x57,
    ];
    out == exp2
}

fn pbkdf2_sha1(password: &[u8], salt: &[u8], rounds: u32, out: &mut [u8]) {
    pbkdf2::pbkdf2_hmac::<Sha1>(password, salt, rounds, out);
}

enum AesCipher {
    K128(Aes128),
    K192(Aes192),
    K256(Aes256),
}

impl AesCipher {
    fn new(key_bits: u32, key: &[u8]) -> Option<Self> {
        match key_bits {
            128 if key.len() >= 16 => Some(AesCipher::K128(Aes128::new(GenericArray::from_slice(&key[..16])))),
            192 if key.len() >= 24 => Some(AesCipher::K192(Aes192::new(GenericArray::from_slice(&key[..24])))),
            256 if key.len() >= 32 => Some(AesCipher::K256(Aes256::new(GenericArray::from_slice(&key[..32])))),
            _ => None,
        }
    }
    fn encrypt_block(&self, block: &mut [u8; 16]) {
        let mut ga = GenericArray::clone_from_slice(block);
        match self {
            AesCipher::K128(c) => c.encrypt_block(&mut ga),
            AesCipher::K192(c) => c.encrypt_block(&mut ga),
            AesCipher::K256(c) => c.encrypt_block(&mut ga),
        }
        block.copy_from_slice(&ga);
    }
}

/// WinZip AES-CTR: 128-bit little-endian counter starting at 1.
struct AesCtr {
    cipher: AesCipher,
    counter: [u8; 16],
    keystream: [u8; 16],
    pos: usize,
}

impl AesCtr {
    fn new(key_bits: u32, key: &[u8]) -> Option<Self> {
        let cipher = AesCipher::new(key_bits, key)?;
        let mut counter = [0u8; 16];
        counter[0] = 1;
        Some(Self { cipher, counter, keystream: [0u8; 16], pos: 16 })
    }
    fn process(&mut self, data: &mut [u8]) {
        for b in data.iter_mut() {
            if self.pos == 16 {
                let mut block = self.counter;
                self.cipher.encrypt_block(&mut block);
                self.keystream = block;
                for c in self.counter.iter_mut() {
                    let (nv, carry) = c.overflowing_add(1);
                    *c = nv;
                    if !carry {
                        break;
                    }
                }
                self.pos = 0;
            }
            *b ^= self.keystream[self.pos];
            self.pos += 1;
        }
    }
}

struct ZipCryptoKeys {
    k0: u32,
    k1: u32,
    k2: u32,
}

fn crc_byte(crc: u32, b: u8) -> u32 {
    static TABLE: std::sync::OnceLock<[u32; 256]> = std::sync::OnceLock::new();
    let t = TABLE.get_or_init(|| {
        let mut t = [0u32; 256];
        for (i, slot) in t.iter_mut().enumerate() {
            let mut c = i as u32;
            for _ in 0..8 {
                c = if c & 1 != 0 { 0xEDB8_8320 ^ (c >> 1) } else { c >> 1 };
            }
            *slot = c;
        }
        t
    });
    t[((crc ^ b as u32) & 0xFF) as usize] ^ (crc >> 8)
}

impl ZipCryptoKeys {
    fn new(password: &[u8]) -> Self {
        let mut k = Self { k0: 0x1234_5678, k1: 0x2345_6789, k2: 0x3456_7890 };
        for &b in password {
            k.update(b);
        }
        k
    }
    fn update(&mut self, p: u8) {
        self.k0 = crc_byte(self.k0, p);
        self.k1 = (self.k1.wrapping_add(self.k0 & 0xFF)).wrapping_mul(134_775_813).wrapping_add(1);
        self.k2 = crc_byte(self.k2, (self.k1 >> 24) as u8);
    }
    fn keystream(&self) -> u8 {
        let t = ((self.k2 | 2) & 0xFFFF) as u16;
        ((t.wrapping_mul(t ^ 1)) >> 8) as u8
    }
    fn encrypt(&mut self, p: u8) -> u8 {
        let c = p ^ self.keystream();
        self.update(p);
        c
    }
    fn decrypt(&mut self, c: u8) -> u8 {
        let p = c ^ self.keystream();
        self.update(p);
        p
    }
}

fn cipher_from_strength(strength: u8) -> Option<(u32, usize)> {
    match strength {
        1 => Some((128, 8)),
        2 => Some((192, 12)),
        3 => Some((256, 16)),
        _ => None,
    }
}

fn read_at(f: &mut File, offset: u64, buf: &mut [u8]) -> std::io::Result<()> {
    f.seek(SeekFrom::Start(offset))?;
    f.read_exact(buf)
}

/// Parses the central directory. Returns Ok(Status::Unsupported) if the file is
/// not a ZIP archive at all; Err((status, msg)) for corrupt/truncated ZIPs.
pub fn read_directory(archive_path: &Path, out: &mut Vec<Entry>) -> std::result::Result<Status, (Status, String)> {
    out.clear();
    let mut f = match File::open(archive_path) {
        Ok(f) => f,
        Err(_) => return Ok(Status::IoError),
    };
    let fsize = match f.metadata() {
        Ok(m) => m.len(),
        Err(_) => return Ok(Status::IoError),
    };
    if fsize < 22 {
        return Ok(Status::Unsupported);
    }
    let tail_len = fsize.min(65557) as usize;
    let mut tail = vec![0u8; tail_len];
    if read_at(&mut f, fsize - tail_len as u64, &mut tail).is_err() {
        return Ok(Status::IoError);
    }
    let mut eocd_pos: Option<usize> = None;
    let mut i = tail.len() - 22;
    loop {
        if rd32(&tail[i..]) == SIG_EOCD {
            let clen = rd16(&tail[i + 20..]) as usize;
            if i + 22 + clen <= tail.len() {
                eocd_pos = Some(i);
                break;
            }
        }
        if i == 0 {
            break;
        }
        i -= 1;
    }
    let Some(ep) = eocd_pos else {
        return Ok(Status::Unsupported);
    };
    let eo = &tail[ep..];
    let mut total_entries = rd16(&eo[10..]) as u64;
    let mut cd_size = rd32(&eo[12..]) as u64;
    let mut cd_offset = rd32(&eo[16..]) as u64;
    let eocd_file_offset = (fsize - tail_len as u64) + ep as u64;
    if total_entries == 0xFFFF || cd_size == 0xFFFF_FFFF || cd_offset == 0xFFFF_FFFF {
        if eocd_file_offset >= 20 {
            let mut loc = [0u8; 20];
            if read_at(&mut f, eocd_file_offset - 20, &mut loc).is_ok() && rd32(&loc) == SIG_ZIP64_LOCATOR {
                let z64_off = rd64(&loc[8..]);
                let mut z64 = [0u8; 56];
                if z64_off.saturating_add(56) <= fsize
                    && read_at(&mut f, z64_off, &mut z64).is_ok()
                    && rd32(&z64) == SIG_ZIP64_EOCD
                {
                    total_entries = rd64(&z64[32..]);
                    cd_size = rd64(&z64[40..]);
                    cd_offset = rd64(&z64[48..]);
                }
            }
        }
    }
    if cd_offset > fsize || cd_size > fsize - cd_offset || cd_size > (1u64 << 31) {
        return Err((Status::Corrupt, "corrupt ZIP: central directory out of bounds".into()));
    }
    let mut cd = vec![0u8; cd_size as usize];
    if cd_size > 0 && read_at(&mut f, cd_offset, &mut cd).is_err() {
        return Ok(Status::IoError);
    }
    let mut pos = 0usize;
    while pos + 46 <= cd.len() && (out.len() as u64) < total_entries {
        let p = &cd[pos..];
        if rd32(p) != SIG_CENTRAL {
            return Err((Status::Corrupt, "corrupt ZIP: bad central directory entry".into()));
        }
        let mut e = Entry {
            version_made: rd16(&p[4..]),
            version_needed: rd16(&p[6..]),
            flags: rd16(&p[8..]),
            method: rd16(&p[10..]),
            dos_time: rd16(&p[12..]),
            dos_date: rd16(&p[14..]),
            crc: rd32(&p[16..]),
            ..Default::default()
        };
        let comp32 = rd32(&p[20..]);
        let uncomp32 = rd32(&p[24..]);
        let nlen = rd16(&p[28..]) as usize;
        let elen = rd16(&p[30..]) as usize;
        let clen = rd16(&p[32..]) as usize;
        e.external_attrs = rd32(&p[38..]);
        let local32 = rd32(&p[42..]);
        let rec_len = 46 + nlen + elen + clen;
        if pos + rec_len > cd.len() {
            return Err((Status::Corrupt, "corrupt ZIP: truncated central directory entry".into()));
        }
        e.name = decode_name(&p[46..46 + nlen], (e.flags & 0x0800) != 0);
        let extra = &p[46 + nlen..46 + nlen + elen];
        let mut comp64 = comp32 as u64;
        let mut uncomp64 = uncomp32 as u64;
        let mut local64 = local32 as u64;
        let method_header = e.method;
        let mut have_aes = false;
        let mut x = 0usize;
        while x + 4 <= extra.len() {
            let id = rd16(&extra[x..]);
            let sz = rd16(&extra[x + 2..]) as usize;
            if x + 4 + sz > extra.len() {
                break;
            }
            let q = &extra[x + 4..x + 4 + sz];
            if id == 0x0001 {
                e.zip64 = true;
                let mut y = 0usize;
                if uncomp32 == 0xFFFF_FFFF && y + 8 <= sz {
                    uncomp64 = rd64(&q[y..]);
                    y += 8;
                }
                if comp32 == 0xFFFF_FFFF && y + 8 <= sz {
                    comp64 = rd64(&q[y..]);
                    y += 8;
                }
                if local32 == 0xFFFF_FFFF && y + 8 <= sz {
                    local64 = rd64(&q[y..]);
                }
            } else if id == 0x9901 && sz >= 7 {
                e.aes_version = rd16(&q[0..]);
                e.aes_strength = q[4];
                e.method = rd16(&q[5..]);
                have_aes = true;
            }
            x += 4 + sz;
        }
        e.encrypted = (e.flags & 0x0001) != 0;
        if method_header == 99 {
            if !have_aes {
                return Ok(Status::Unsupported);
            }
            e.aes = true;
            if !(1..=3).contains(&e.aes_strength) {
                return Ok(Status::Unsupported);
            }
        }
        e.comp_size = comp64;
        e.uncomp_size = uncomp64;
        e.local_offset = local64;
        if e.local_offset > fsize {
            return Err((Status::Corrupt, "corrupt ZIP: local header offset out of bounds".into()));
        }
        out.push(e);
        pos += rec_len;
    }
    Ok(Status::Ok)
}

/// Streams decompressed bytes of one entry into `sink`. `sink` returning false
/// cancels. Verifies AES HMAC, CRC and sizes.
pub fn extract_entry(
    archive_path: &Path,
    entry: &Entry,
    password: &str,
    sink: &mut dyn FnMut(&[u8]) -> bool,
) -> (Status, String) {
    if entry.is_dir() {
        return (Status::Ok, String::new());
    }
    let mut f = match File::open(archive_path) {
        Ok(f) => f,
        Err(e) => return (Status::IoError, format!("cannot open archive: {e}")),
    };
    let mut lh = [0u8; 30];
    if read_at(&mut f, entry.local_offset, &mut lh).is_err() || rd32(&lh) != SIG_LOCAL {
        return (Status::Corrupt, "corrupt ZIP: bad local file header".into());
    }
    let name_len = rd16(&lh[26..]) as u64;
    let extra_len = rd16(&lh[28..]) as u64;
    let data_offset = entry.local_offset + 30 + name_len + extra_len;
    if f.seek(SeekFrom::Start(data_offset)).is_err() {
        return (Status::Corrupt, "corrupt ZIP: data offset out of bounds".into());
    }

    let aes = entry.encrypted && entry.aes;
    let mut remaining = entry.comp_size;
    let mut ctr: Option<AesCtr> = None;
    let mut hmac: Option<HmacSha1> = None;
    let mut zc_keys: Option<ZipCryptoKeys> = None;

    if entry.encrypted {
        if password.is_empty() {
            return (Status::BadPassword, "Password required".into());
        }
        if aes {
            let Some((key_bits, salt_len)) = cipher_from_strength(entry.aes_strength) else {
                return (Status::Unsupported, "unsupported AES strength".into());
            };
            let key_len = (key_bits / 8) as usize;
            if remaining < (salt_len + 2 + 10) as u64 {
                return (Status::Corrupt, "corrupt ZIP: encrypted entry too short".into());
            }
            let mut salt = [0u8; 16];
            let mut verifier = [0u8; 2];
            if f.read_exact(&mut salt[..salt_len]).is_err() || f.read_exact(&mut verifier).is_err() {
                return (Status::Corrupt, "truncated archive".into());
            }
            let mut dk = [0u8; 66];
            let dk_len = 2 * key_len + 2;
            pbkdf2_sha1(password.as_bytes(), &salt[..salt_len], 1000, &mut dk[..dk_len]);
            if verifier[..] != dk[2 * key_len..2 * key_len + 2] {
                return (Status::BadPassword, "Wrong password".into());
            }
            let key = &dk[..key_len];
            let mac_key = &dk[key_len..2 * key_len];
            let mac = match <HmacSha1 as Mac>::new_from_slice(mac_key) {
                Ok(m) => m,
                Err(_) => return (Status::IoError, "crypto init failed".into()),
            };
            let Some(c) = AesCtr::new(key_bits, key) else {
                return (Status::IoError, "crypto init failed".into());
            };
            ctr = Some(c);
            hmac = Some(mac);
            remaining -= (salt_len + 2 + 10) as u64;
        } else {
            if remaining < 12 {
                return (Status::Corrupt, "corrupt ZIP: encrypted entry too short".into());
            }
            let mut hdr = [0u8; 12];
            if f.read_exact(&mut hdr).is_err() {
                return (Status::Corrupt, "truncated archive".into());
            }
            let mut keys = ZipCryptoKeys::new(password.as_bytes());
            for b in hdr.iter_mut() {
                *b = keys.decrypt(*b);
            }
            let check = if entry.flags & 0x0008 != 0 {
                (entry.dos_time >> 8) as u8
            } else {
                (entry.crc >> 24) as u8
            };
            if hdr[11] != check {
                return (Status::BadPassword, "Wrong password".into());
            }
            remaining -= 12;
            zc_keys = Some(keys);
        }
    }

    let use_inflate = entry.method == 8;
    if entry.method != 0 && entry.method != 8 {
        return (
            Status::Unsupported,
            format!(
                "unsupported ZIP compression method {} (only store and deflate are supported for encrypted archives)",
                entry.method
            ),
        );
    }
    let mut decomp = if use_inflate { Some(Decompress::new(false)) } else { None };
    let mut produced: u64 = 0;
    let mut crc_hasher = crc32fast::Hasher::new();
    let mut stream_end = !use_inflate;

    let mut inbuf = vec![0u8; 64 * 1024];
    let mut outbuf = vec![0u8; 64 * 1024];
    let mut left = remaining;
    let mut cancelled = false;

    while left > 0 {
        let want = inbuf.len().min(left as usize);
        if f.read_exact(&mut inbuf[..want]).is_err() {
            return (Status::Corrupt, "truncated archive".into());
        }
        left -= want as u64;
        let chunk = &mut inbuf[..want];
        if let (Some(mac), Some(c)) = (hmac.as_mut(), ctr.as_mut()) {
            mac.update(chunk);
            c.process(chunk);
        } else if let Some(keys) = zc_keys.as_mut() {
            for b in chunk.iter_mut() {
                *b = keys.decrypt(*b);
            }
        }
        if use_inflate {
            let dec = decomp.as_mut().unwrap();
            let mut local_pos = 0usize;
            loop {
                if stream_end {
                    break;
                }
                let in_before = dec.total_in();
                let out_before = dec.total_out();
                let status = dec.decompress(&chunk[local_pos..], &mut outbuf, FlushDecompress::None);
                let consumed = (dec.total_in() - in_before) as usize;
                let have = (dec.total_out() - out_before) as usize;
                local_pos += consumed;
                if have > 0 {
                    crc_hasher.update(&outbuf[..have]);
                    produced += have as u64;
                    if !sink(&outbuf[..have]) {
                        cancelled = true;
                        break;
                    }
                }
                match status {
                    Ok(ZStatus::StreamEnd) => {
                        stream_end = true;
                        break;
                    }
                    Ok(_) => {}
                    Err(_) => return (Status::Corrupt, "corrupt deflate stream".into()),
                }
                if consumed == 0 && have == 0 {
                    break;
                }
            }
            if cancelled {
                break;
            }
        } else {
            crc_hasher.update(chunk);
            produced += want as u64;
            if !sink(chunk) {
                cancelled = true;
                break;
            }
        }
    }
    if cancelled {
        return (Status::Cancelled, String::new());
    }
    if use_inflate && !stream_end {
        return (Status::Corrupt, "truncated deflate stream".into());
    }
    if let Some(mac) = hmac {
        let mut tag = [0u8; 10];
        if f.read_exact(&mut tag).is_err() {
            return (Status::Corrupt, "truncated archive".into());
        }
        let digest = mac.finalize().into_bytes();
        let mut diff = 0u8;
        for i in 0..10 {
            diff |= tag[i] ^ digest[i];
        }
        if diff != 0 {
            return (Status::BadPassword, "Wrong password or corrupt data (AES authentication failed)".into());
        }
    }
    if produced != entry.uncomp_size {
        return (Status::Corrupt, "corrupt ZIP: uncompressed size mismatch".into());
    }
    let crc = crc_hasher.finalize();
    if !(aes && entry.aes_version == 2 && entry.crc == 0) && crc != entry.crc {
        return (Status::Corrupt, "corrupt ZIP: CRC mismatch".into());
    }
    (Status::Ok, String::new())
}

/// DOS date/time -> unix seconds (local time).
pub fn dos_to_unix(date: u16, time: u16) -> i64 {
    #[cfg(unix)]
    {
        let mut tm: libc::tm = unsafe { std::mem::zeroed() };
        tm.tm_year = ((date >> 9) & 0x7F) as i32 + 80;
        tm.tm_mon = ((date >> 5) & 0x0F) as i32 - 1;
        tm.tm_mday = (date & 0x1F) as i32;
        tm.tm_hour = ((time >> 11) & 0x1F) as i32;
        tm.tm_min = ((time >> 5) & 0x3F) as i32;
        tm.tm_sec = ((time & 0x1F) * 2) as i32;
        tm.tm_isdst = -1;
        let t = unsafe { libc::mktime(&mut tm) };
        if t == -1 {
            0
        } else {
            t as i64
        }
    }
    #[cfg(not(unix))]
    {
        let _ = (date, time);
        0
    }
}

/// unix seconds -> DOS date/time (local time).
pub fn unix_to_dos(unix: i64) -> (u16, u16) {
    #[cfg(unix)]
    {
        let tt = unix as libc::time_t;
        let mut tm: libc::tm = unsafe { std::mem::zeroed() };
        let ok = unsafe { !libc::localtime_r(&tt, &mut tm).is_null() };
        if !ok {
            return (((1 << 5) | 1) as u16, 0);
        }
        let year = tm.tm_year + 1900;
        if year < 1980 {
            return (((1 << 5) | 1) as u16, 0);
        }
        let year = year.min(2107);
        let date = (((year - 1980) << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday) as u16;
        let time = ((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2)) as u16;
        (date, time)
    }
    #[cfg(not(unix))]
    {
        let _ = unix;
        (((1 << 5) | 1) as u16, 0)
    }
}

// ---- Creation --------------------------------------------------------------

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CryptoMode {
    None,
    Aes256,
    ZipCrypto,
}

#[derive(Debug, Clone)]
pub enum ItemSource {
    File(String),
    Synthetic(String),
    Dir,
    Symlink(String),
}

#[derive(Debug, Clone)]
pub struct CreateItem {
    pub name: String,
    pub source: ItemSource,
    pub mode: u32,
    pub mtime: i64,
    pub size: u64,
}

#[derive(Debug, Clone)]
pub struct CreateParams {
    pub crypto: CryptoMode,
    pub password: String,
    pub level: i32,
    pub tmp_path: String,
}

struct CentralRecord {
    name: Vec<u8>,
    flags: u16,
    method_field: u16,
    dos_time: u16,
    dos_date: u16,
    crc_field: u32,
    payload_size: u64,
    uncomp_size: u64,
    local_offset: u64,
    external_attrs: u32,
    extra: Vec<u8>,
    zip64: bool,
}

fn put16(v: &mut Vec<u8>, x: u16) {
    v.extend_from_slice(&x.to_le_bytes());
}
fn put32(v: &mut Vec<u8>, x: u32) {
    v.extend_from_slice(&x.to_le_bytes());
}
fn put64(v: &mut Vec<u8>, x: u64) {
    v.extend_from_slice(&x.to_le_bytes());
}

enum Stage {
    Raw(BufWriter<File>),
    Deflate(DeflateEncoder<BufWriter<File>>),
}

impl Stage {
    fn write_all(&mut self, data: &[u8]) -> std::io::Result<()> {
        match self {
            Stage::Raw(w) => w.write_all(data),
            Stage::Deflate(w) => w.write_all(data),
        }
    }
    fn finish(self) -> std::io::Result<()> {
        match self {
            Stage::Raw(mut w) => w.flush(),
            Stage::Deflate(w) => {
                let mut inner = w.finish()?;
                inner.flush()
            }
        }
    }
}

/// Creates an encrypted ZIP/JAR archive. Writes to `params.tmp_path`.
/// `progress(done_bytes, total_bytes, current_name)` returns false to cancel.
pub fn create_zip(
    params: &CreateParams,
    items: &[CreateItem],
    progress: &mut dyn FnMut(u64, u64, &str) -> bool,
) -> (Status, String) {
    if !matches!(params.crypto, CryptoMode::None) && params.password.is_empty() {
        return (Status::BadPassword, "password required for encryption".into());
    }
    let out_file = match OpenOptions::new().write(true).create(true).truncate(true).open(&params.tmp_path) {
        Ok(f) => f,
        Err(e) => return (Status::IoError, format!("cannot create output file: {e}")),
    };
    let mut out = BufWriter::new(out_file);
    let entry_tmp = format!("{}.entry", params.tmp_path);
    let mut offset: u64 = 0;
    let total_bytes: u64 = items
        .iter()
        .filter(|i| !matches!(i.source, ItemSource::Dir))
        .map(|i| i.size)
        .sum();
    let mut done_bytes: u64 = 0;
    let mut records: Vec<CentralRecord> = Vec::with_capacity(items.len());
    let mut any_zip64 = false;
    let level = params.level.clamp(0, 9) as u32;

    macro_rules! bail {
        ($st:expr, $msg:expr) => {{
            let _ = out.flush();
            let _ = std::fs::remove_file(&entry_tmp);
            return ($st, $msg.to_string());
        }};
    }

    for item in items {
        let mut name = item.name.replace('\\', "/");
        let is_dir = matches!(item.source, ItemSource::Dir);
        if is_dir && !name.ends_with('/') {
            name.push('/');
        }
        let name_bytes = name.as_bytes().to_vec();
        let (dos_date, dos_time) = unix_to_dos(item.mtime);
        let local_offset = offset;

        let mut uncomp: u64 = 0;
        let mut comp: u64 = 0;
        let mut crc: u32;
        let mut method: u16 = 0;
        let mut has_data = false;
        let mut compress = false;
        let mut mem: Vec<u8> = Vec::new();

        match &item.source {
            ItemSource::Dir => {}
            ItemSource::Symlink(target) => {
                mem = target.as_bytes().to_vec();
                has_data = true;
            }
            ItemSource::Synthetic(data) => {
                mem = data.as_bytes().to_vec();
                has_data = true;
                compress = level > 0 && mem.len() > 128;
            }
            ItemSource::File(_) => {
                has_data = true;
                compress = level > 0;
            }
        }

        let mut crc_hasher = crc32fast::Hasher::new();
        if has_data {
            let Ok(stage_file) = OpenOptions::new().write(true).create(true).truncate(true).open(&entry_tmp) else {
                bail!(Status::IoError, "cannot create temporary file");
            };
            let inner = BufWriter::new(stage_file);
            let mut stage = if compress {
                method = 8;
                Stage::Deflate(DeflateEncoder::new(inner, Compression::new(level)))
            } else {
                Stage::Raw(inner)
            };
            let mut failed = false;
            let mut cancelled = false;

            let mut feed = |stage: &mut Stage, chunk: &[u8]| -> bool {
                crc_hasher.update(chunk);
                uncomp += chunk.len() as u64;
                stage.write_all(chunk).is_ok()
            };

            match &item.source {
                ItemSource::Symlink(_) | ItemSource::Synthetic(_) => {
                    let mut pos = 0usize;
                    while pos < mem.len() {
                        let n = (mem.len() - pos).min(64 * 1024);
                        if !feed(&mut stage, &mem[pos..pos + n]) {
                            failed = true;
                            break;
                        }
                        pos += n;
                        done_bytes += n as u64;
                        if !progress(done_bytes, total_bytes, &name) {
                            cancelled = true;
                            break;
                        }
                    }
                }
                ItemSource::File(path) => match File::open(path) {
                    Err(e) => bail!(Status::IoError, format!("cannot open: {path}: {e}")),
                    Ok(mut src) => {
                        let mut buf = vec![0u8; 64 * 1024];
                        loop {
                            match src.read(&mut buf) {
                                Ok(0) => break,
                                Ok(n) => {
                                    if !feed(&mut stage, &buf[..n]) {
                                        failed = true;
                                        break;
                                    }
                                    done_bytes += n as u64;
                                    if !progress(done_bytes, total_bytes, &name) {
                                        cancelled = true;
                                        break;
                                    }
                                }
                                Err(e) => bail!(Status::IoError, format!("read error: {e}")),
                            }
                        }
                    }
                },
                ItemSource::Dir => {}
            }
            if let Err(_e) = stage.finish() {
                failed = true;
            }
            if cancelled {
                bail!(Status::Cancelled, "Cancelled");
            }
            if failed {
                bail!(Status::IoError, "error writing temporary entry data");
            }
            comp = std::fs::metadata(&entry_tmp).map(|m| m.len()).unwrap_or(0);
            let _ = method;
        } else {
            method = 0;
        }
        crc = crc_hasher.finalize();

        let enc = !matches!(params.crypto, CryptoMode::None) && !is_dir;
        let aes = matches!(params.crypto, CryptoMode::Aes256) && enc;
        let zc = matches!(params.crypto, CryptoMode::ZipCrypto) && enc;
        let flags: u16 = 0x0800 | if enc { 0x0001 } else { 0 };
        let method_field: u16 = if aes { 99 } else { method };
        let crc_field: u32 = if aes { 0 } else { crc };
        let payload_size: u64 = if aes { 16 + 2 + comp + 10 } else if zc { 12 + comp } else { comp };
        let uncomp_size = uncomp;

        let unix_mode: u32 = if is_dir {
            0o040000 | (item.mode & 0o777)
        } else if matches!(item.source, ItemSource::Symlink(_)) {
            0o120000 | 0o777
        } else {
            0o100000 | (item.mode & 0o777)
        };
        let dos_attr: u32 = if is_dir { 0x10 } else { 0 };
        let external_attrs = (unix_mode << 16) | dos_attr;

        let comp_big = payload_size > 0xFFFF_FFFF;
        let uncomp_big = uncomp_size > 0xFFFF_FFFF;
        let off_big = local_offset > 0xFFFF_FFFF;
        let zip64 = comp_big || uncomp_big || off_big;
        if zip64 {
            any_zip64 = true;
        }

        let mut aes_extra = Vec::new();
        if aes {
            put16(&mut aes_extra, 0x9901);
            put16(&mut aes_extra, 7);
            put16(&mut aes_extra, 2); // AE-2
            put16(&mut aes_extra, 0x4541); // "AE"
            aes_extra.push(3); // AES-256
            put16(&mut aes_extra, method);
        }
        let mut local_extra = aes_extra.clone();
        if comp_big || uncomp_big {
            put16(&mut local_extra, 0x0001);
            put16(&mut local_extra, 16);
            put64(&mut local_extra, uncomp_size);
            put64(&mut local_extra, payload_size);
        }
        let mut central_extra = aes_extra;
        if zip64 {
            let fields = (uncomp_big as u16) * 8 + (comp_big as u16) * 8 + (off_big as u16) * 8;
            put16(&mut central_extra, 0x0001);
            put16(&mut central_extra, fields);
            if uncomp_big {
                put64(&mut central_extra, uncomp_size);
            }
            if comp_big {
                put64(&mut central_extra, payload_size);
            }
            if off_big {
                put64(&mut central_extra, local_offset);
            }
        }

        let version_needed: u16 = if aes { 51 } else { 20 };
        let mut lh = Vec::with_capacity(30);
        put32(&mut lh, SIG_LOCAL);
        put16(&mut lh, version_needed);
        put16(&mut lh, flags);
        put16(&mut lh, method_field);
        put16(&mut lh, dos_time);
        put16(&mut lh, dos_date);
        put32(&mut lh, crc_field);
        put32(&mut lh, if comp_big { 0xFFFF_FFFF } else { payload_size as u32 });
        put32(&mut lh, if uncomp_big { 0xFFFF_FFFF } else { uncomp_size as u32 });
        put16(&mut lh, name_bytes.len() as u16);
        put16(&mut lh, local_extra.len() as u16);
        if out.write_all(&lh).is_err() || out.write_all(&name_bytes).is_err() || out.write_all(&local_extra).is_err() {
            bail!(Status::IoError, "error writing archive");
        }
        offset += (lh.len() + name_bytes.len() + local_extra.len()) as u64;

        if !has_data {
            // Directory: no payload.
        } else if !enc {
            if comp > 0 {
                let Ok(mut staged) = File::open(&entry_tmp) else {
                    bail!(Status::IoError, "cannot read staged entry data");
                };
                let mut left = comp;
                let mut buf = vec![0u8; 64 * 1024];
                while left > 0 {
                    let want = buf.len().min(left as usize);
                    if staged.read_exact(&mut buf[..want]).is_err() || out.write_all(&buf[..want]).is_err() {
                        bail!(Status::IoError, "error copying staged entry data");
                    }
                    left -= want as u64;
                }
                offset += comp;
            }
        } else {
            let staged = if comp > 0 {
                match File::open(&entry_tmp) {
                    Ok(f) => Some(BufReader::new(f)),
                    Err(_) => bail!(Status::IoError, "cannot read staged entry data"),
                }
            } else {
                None
            };
            let mut staged = staged;
            let mut buf = vec![0u8; 64 * 1024];
            if aes {
                let mut salt = [0u8; 16];
                rand::thread_rng().fill_bytes(&mut salt);
                let mut dk = [0u8; 66];
                pbkdf2_sha1(params.password.as_bytes(), &salt, 1000, &mut dk);
                let mut mac = match <HmacSha1 as Mac>::new_from_slice(&dk[32..64]) {
                    Ok(m) => m,
                    Err(_) => bail!(Status::IoError, "crypto init failed"),
                };
                let Some(mut c) = AesCtr::new(256, &dk[..32]) else {
                    bail!(Status::IoError, "crypto init failed");
                };
                if out.write_all(&salt).is_err() || out.write_all(&dk[64..66]).is_err() {
                    bail!(Status::IoError, "error writing archive");
                }
                offset += 18;
                let mut left = comp;
                while left > 0 {
                    let want = buf.len().min(left as usize);
                    if staged.as_mut().unwrap().read_exact(&mut buf[..want]).is_err() {
                        bail!(Status::IoError, "error reading staged entry data");
                    }
                    c.process(&mut buf[..want]);
                    mac.update(&buf[..want]);
                    if out.write_all(&buf[..want]).is_err() {
                        bail!(Status::IoError, "error writing archive");
                    }
                    left -= want as u64;
                }
                let digest = mac.finalize().into_bytes();
                if out.write_all(&digest[..10]).is_err() {
                    bail!(Status::IoError, "error writing archive");
                }
                offset += comp + 10;
            } else {
                let mut keys = ZipCryptoKeys::new(params.password.as_bytes());
                let mut header = [0u8; 12];
                rand::thread_rng().fill_bytes(&mut header[..11]);
                header[11] = (crc >> 24) as u8;
                for b in header.iter_mut() {
                    *b = keys.encrypt(*b);
                }
                if out.write_all(&header).is_err() {
                    bail!(Status::IoError, "error writing archive");
                }
                offset += 12;
                let mut left = comp;
                while left > 0 {
                    let want = buf.len().min(left as usize);
                    if staged.as_mut().unwrap().read_exact(&mut buf[..want]).is_err() {
                        bail!(Status::IoError, "error reading staged entry data");
                    }
                    for b in buf[..want].iter_mut() {
                        *b = keys.encrypt(*b);
                    }
                    if out.write_all(&buf[..want]).is_err() {
                        bail!(Status::IoError, "error writing archive");
                    }
                    left -= want as u64;
                }
                offset += comp;
            }
        }

        records.push(CentralRecord {
            name: name_bytes,
            flags,
            method_field,
            dos_time,
            dos_date,
            crc_field,
            payload_size,
            uncomp_size,
            local_offset,
            external_attrs,
            extra: central_extra,
            zip64,
        });
        if !progress(done_bytes, total_bytes, &name) {
            bail!(Status::Cancelled, "Cancelled");
        }
    }

    let cd_offset = offset;
    for rec in &records {
        let mut ch = Vec::with_capacity(46);
        put32(&mut ch, SIG_CENTRAL);
        put16(&mut ch, (3 << 8) | 51);
        put16(&mut ch, if rec.method_field == 99 { 51 } else { 20 });
        put16(&mut ch, rec.flags);
        put16(&mut ch, rec.method_field);
        put16(&mut ch, rec.dos_time);
        put16(&mut ch, rec.dos_date);
        put32(&mut ch, rec.crc_field);
        put32(&mut ch, if rec.payload_size > 0xFFFF_FFFF { 0xFFFF_FFFF } else { rec.payload_size as u32 });
        put32(&mut ch, if rec.uncomp_size > 0xFFFF_FFFF { 0xFFFF_FFFF } else { rec.uncomp_size as u32 });
        put16(&mut ch, rec.name.len() as u16);
        put16(&mut ch, rec.extra.len() as u16);
        put16(&mut ch, 0);
        put16(&mut ch, 0);
        put16(&mut ch, 0);
        put32(&mut ch, rec.external_attrs);
        put32(&mut ch, if rec.local_offset > 0xFFFF_FFFF { 0xFFFF_FFFF } else { rec.local_offset as u32 });
        if out.write_all(&ch).is_err() || out.write_all(&rec.name).is_err() || out.write_all(&rec.extra).is_err() {
            bail!(Status::IoError, "error writing central directory");
        }
        offset += (ch.len() + rec.name.len() + rec.extra.len()) as u64;
    }
    let cd_size = offset - cd_offset;
    let n = records.len() as u64;
    let need64 = any_zip64 || n > 0xFFFF || cd_size > 0xFFFF_FFFF || cd_offset > 0xFFFF_FFFF;
    if need64 {
        let z64_off = offset;
        let mut z = Vec::new();
        put32(&mut z, SIG_ZIP64_EOCD);
        put64(&mut z, 44);
        put16(&mut z, (3 << 8) | 45);
        put16(&mut z, 45);
        put32(&mut z, 0);
        put32(&mut z, 0);
        put64(&mut z, n);
        put64(&mut z, n);
        put64(&mut z, cd_size);
        put64(&mut z, cd_offset);
        put32(&mut z, SIG_ZIP64_LOCATOR);
        put32(&mut z, 0);
        put64(&mut z, z64_off);
        put32(&mut z, 1);
        if out.write_all(&z).is_err() {
            bail!(Status::IoError, "error writing archive");
        }
    }
    let mut eo = Vec::new();
    put32(&mut eo, SIG_EOCD);
    put16(&mut eo, 0);
    put16(&mut eo, 0);
    put16(&mut eo, n.min(0xFFFF) as u16);
    put16(&mut eo, n.min(0xFFFF) as u16);
    put32(&mut eo, cd_size.min(0xFFFF_FFFF) as u32);
    put32(&mut eo, cd_offset.min(0xFFFF_FFFF) as u32);
    put16(&mut eo, 0);
    if out.write_all(&eo).is_err() || out.flush().is_err() {
        bail!(Status::IoError, "error writing archive");
    }
    let _ = out.flush();
    let _ = std::fs::remove_file(&entry_tmp);
    (Status::Ok, String::new())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn crypto_self_test() {
        assert!(aes_self_test());
    }

    #[cfg(unix)]
    #[test]
    fn dos_roundtrip() {
        let (d, t) = unix_to_dos(1_700_000_000);
        let back = dos_to_unix(d, t);
        assert!((back - 1_700_000_000).abs() <= 2);
    }
}
