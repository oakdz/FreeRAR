// FreeRAR core — libarchive backend (safe wrapper, all unsafe confined here)
// SPDX-License-Identifier: GPL-3.0-or-later

use std::ffi::{CStr, CString, OsStr};
use std::fs::{self, File, OpenOptions};
use std::io::{Read, Seek, SeekFrom, Write};
use std::os::raw::{c_char, c_int, c_long, c_void};
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use crate::entry::{format_time, mode_string, Entry};
use crate::error::{ErrorCode, FreerarError, Result};
use crate::format::{human_size, FormatId};
use crate::options::{
    CreateItem, CreateOptions, CreateSource, ExtractOptions, ListResult, OverwritePolicy, ResultInfo,
};
use crate::progress::{OpContext, Progress};
use crate::security::{clean_path_join, unique_name_utf8};

#[allow(non_camel_case_types)]
type la_int64_t = i64;
#[allow(non_camel_case_types)]
type la_ssize_t = isize;

#[repr(C)]
struct Archive {
    _private: [u8; 0],
}
#[repr(C)]
struct ArchiveEntry {
    _private: [u8; 0],
}

const ARCHIVE_OK: c_int = 0;
const ARCHIVE_EOF: c_int = 1;
const ARCHIVE_WARN: c_int = -20;
const ARCHIVE_FORMAT_RAW: c_int = 0x90000;
const AE_IFREG: u32 = 0o100000;
const AE_IFLNK: u32 = 0o120000;
const AE_IFDIR: u32 = 0o040000;

#[link(name = "archive")]
extern "C" {
    fn archive_read_new() -> *mut Archive;
    fn archive_read_support_filter_all(a: *mut Archive) -> c_int;
    fn archive_read_support_format_all(a: *mut Archive) -> c_int;
    fn archive_read_support_format_raw(a: *mut Archive) -> c_int;
    fn archive_read_open_filename(a: *mut Archive, filename: *const c_char, block_size: usize) -> c_int;
    fn archive_read_open_filename_w(a: *mut Archive, filename: *const u16, block_size: usize) -> c_int;
    fn archive_read_next_header(a: *mut Archive, entry: *mut *mut ArchiveEntry) -> c_int;
    fn archive_read_data(a: *mut Archive, buff: *mut c_void, size: usize) -> la_ssize_t;
    fn archive_read_free(a: *mut Archive) -> c_int;
    fn archive_error_string(a: *mut Archive) -> *const c_char;
    fn archive_format(a: *mut Archive) -> c_int;

    fn archive_entry_pathname(e: *mut ArchiveEntry) -> *const c_char;
    fn archive_entry_pathname_utf8(e: *mut ArchiveEntry) -> *const c_char;
    fn archive_entry_size(e: *mut ArchiveEntry) -> la_int64_t;
    fn archive_entry_size_is_set(e: *mut ArchiveEntry) -> c_int;
    fn archive_entry_mtime(e: *mut ArchiveEntry) -> la_int64_t;
    fn archive_entry_mtime_is_set(e: *mut ArchiveEntry) -> c_int;
    fn archive_entry_mode(e: *mut ArchiveEntry) -> u32;
    fn archive_entry_filetype(e: *mut ArchiveEntry) -> u32;
    fn archive_entry_is_encrypted(e: *mut ArchiveEntry) -> c_int;
    fn archive_entry_symlink(e: *mut ArchiveEntry) -> *const c_char;
    fn archive_entry_symlink_utf8(e: *mut ArchiveEntry) -> *const c_char;
    fn archive_entry_hardlink(e: *mut ArchiveEntry) -> *const c_char;

    fn archive_entry_new() -> *mut ArchiveEntry;
    fn archive_entry_free(e: *mut ArchiveEntry);
    fn archive_entry_set_pathname_utf8(e: *mut ArchiveEntry, s: *const c_char);
    fn archive_entry_set_filetype(e: *mut ArchiveEntry, t: u32);
    fn archive_entry_set_perm(e: *mut ArchiveEntry, p: u32);
    fn archive_entry_set_mtime(e: *mut ArchiveEntry, mtime: la_int64_t, ns: c_long);
    fn archive_entry_set_size(e: *mut ArchiveEntry, size: la_int64_t);
    fn archive_entry_set_symlink_utf8(e: *mut ArchiveEntry, s: *const c_char);

    fn archive_write_new() -> *mut Archive;
    fn archive_write_set_format_7zip(a: *mut Archive) -> c_int;
    fn archive_write_set_format_zip(a: *mut Archive) -> c_int;
    fn archive_write_set_format_pax_restricted(a: *mut Archive) -> c_int;
    fn archive_write_set_format_raw(a: *mut Archive) -> c_int;
    fn archive_write_set_format_cpio_newc(a: *mut Archive) -> c_int;
    fn archive_write_set_format_ar_svr4(a: *mut Archive) -> c_int;
    fn archive_write_set_format_iso9660(a: *mut Archive) -> c_int;
    fn archive_write_set_format_xar(a: *mut Archive) -> c_int;
    fn archive_write_add_filter_gzip(a: *mut Archive) -> c_int;
    fn archive_write_add_filter_bzip2(a: *mut Archive) -> c_int;
    fn archive_write_add_filter_xz(a: *mut Archive) -> c_int;
    fn archive_write_add_filter_zstd(a: *mut Archive) -> c_int;
    fn archive_write_add_filter_lz4(a: *mut Archive) -> c_int;
    fn archive_write_set_format_option(a: *mut Archive, module: *const c_char, option: *const c_char, value: *const c_char) -> c_int;
    fn archive_write_set_filter_option(a: *mut Archive, module: *const c_char, option: *const c_char, value: *const c_char) -> c_int;
    fn archive_write_open_filename(a: *mut Archive, filename: *const c_char) -> c_int;
    fn archive_write_open_filename_w(a: *mut Archive, filename: *const u16) -> c_int;
    fn archive_write_header(a: *mut Archive, entry: *mut ArchiveEntry) -> c_int;
    fn archive_write_data(a: *mut Archive, data: *const c_void, size: usize) -> la_ssize_t;
    fn archive_write_close(a: *mut Archive) -> c_int;
    fn archive_write_free(a: *mut Archive) -> c_int;
}

struct ReadArchive(*mut Archive);
impl ReadArchive {
    fn new() -> Result<Self> {
        let p = unsafe { archive_read_new() };
        if p.is_null() {
            Err(FreerarError::general("out of memory"))
        } else {
            Ok(Self(p))
        }
    }
}
impl Drop for ReadArchive {
    fn drop(&mut self) {
        unsafe {
            archive_read_free(self.0);
        }
    }
}

struct WriteArchive(*mut Archive);
impl WriteArchive {
    fn new() -> Result<Self> {
        let p = unsafe { archive_write_new() };
        if p.is_null() {
            Err(FreerarError::general("out of memory"))
        } else {
            Ok(Self(p))
        }
    }
}
impl Drop for WriteArchive {
    fn drop(&mut self) {
        unsafe {
            archive_write_free(self.0);
        }
    }
}

fn cstr_ptr(p: *const c_char) -> String {
    if p.is_null() {
        return String::new();
    }
    unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned()
}

fn aerr(a: *mut Archive, fallback: &str) -> String {
    let s = cstr_ptr(unsafe { archive_error_string(a) });
    if s.is_empty() {
        fallback.to_owned()
    } else {
        s
    }
}

fn to_cstring(s: &str) -> CString {
    CString::new(s.as_bytes().iter().copied().filter(|b| *b != 0).collect::<Vec<u8>>())
        .unwrap_or_else(|_| CString::new("").unwrap())
}

#[cfg(unix)]
fn path_cstring(path: &Path) -> CString {
    use std::os::unix::ffi::OsStrExt;
    let bytes: Vec<u8> = path.as_os_str().as_bytes().iter().copied().filter(|b| *b != 0).collect();
    CString::new(bytes).unwrap_or_else(|_| CString::new("").unwrap())
}

#[cfg(windows)]
fn path_wide(path: &Path) -> Vec<u16> {
    use std::os::windows::ffi::OsStrExt;
    path.as_os_str().encode_wide().chain(std::iter::once(0)).collect()
}

/// Classifies libarchive error text into stable error codes.
pub fn classify_text(msg: &str) -> ErrorCode {
    let l = msg.to_ascii_lowercase();
    if l.contains("passphrase") || l.contains("encrypt") || l.contains("password") {
        return ErrorCode::BadPassword;
    }
    if l.contains("unrecognized archive")
        || l.contains("unsupported")
        || l.contains("not supported")
        || l.contains("cannot guess")
    {
        return ErrorCode::Unsupported;
    }
    if l.contains("no such file")
        || l.contains("failed to open")
        || l.contains("can't open")
        || l.contains("cannot open")
        || l.contains("permission denied")
    {
        return ErrorCode::General;
    }
    ErrorCode::Corrupt
}

fn looks_like_compressed_stream(path: &Path) -> bool {
    let Ok(mut f) = File::open(path) else { return false };
    let mut s = [0u8; 6];
    let n = f.read(&mut s).unwrap_or(0);
    if n >= 2 && s[0] == 0x1F && s[1] == 0x8B {
        return true;
    }
    if n >= 3 && &s[..3] == b"BZh" {
        return true;
    }
    if n >= 6 && s[..6] == [0xFD, 0x37, 0x7A, 0x58, 0x5A, 0x00] {
        return true;
    }
    if n >= 4 && s[..4] == [0x28, 0xB5, 0x2F, 0xFD] {
        return true;
    }
    if n >= 4 && s[..4] == [0x04, 0x22, 0x4D, 0x18] {
        return true;
    }
    if n >= 2 && s[0] == 0x1F && s[1] == 0x9D {
        return true;
    }
    if n >= 3 && s[0] == 0x5D && s[1] == 0x00 && s[2] == 0x00 {
        return true;
    }
    false
}

/// Destination name derived from a single-file compressed archive name.
pub fn derived_single_name(archive_path: &str) -> String {
    let base = Path::new(archive_path)
        .file_name()
        .and_then(OsStr::to_str)
        .unwrap_or(archive_path);
    let lower = base.to_ascii_lowercase();
    const EXTS: [&str; 11] = [".gzip", ".bzip2", ".lz4", ".lzma", ".zstd", ".bz2", ".zst", ".xz", ".gz", ".lz", ".z"];
    for e in EXTS {
        if lower.len() > e.len() && lower.ends_with(e) {
            return base[..base.len() - e.len()].to_owned();
        }
    }
    format!("{base}.out")
}

fn open_reader_raw(a: *mut Archive, path: &Path) -> std::result::Result<(), String> {
    unsafe {
        archive_read_support_filter_all(a);
        let compressed = looks_like_compressed_stream(path);
        let name = path.to_string_lossy().to_ascii_lowercase();
        let ext_known = FormatId::from_extension(&name).is_some();
        let single_ext = FormatId::from_extension(&name).map(|f| f.is_single_file()).unwrap_or(false);
        if compressed && (!ext_known || single_ext) {
            archive_read_support_format_raw(a);
        } else {
            archive_read_support_format_all(a);
            if compressed {
                archive_read_support_format_raw(a);
            }
        }
    }
    #[cfg(unix)]
    let r = {
        let c = path_cstring(path);
        unsafe { archive_read_open_filename(a, c.as_ptr(), 102400) }
    };
    #[cfg(windows)]
    let r = {
        let w = path_wide(path);
        unsafe { archive_read_open_filename_w(a, w.as_ptr(), 102400) }
    };
    if r != ARCHIVE_OK {
        return Err(aerr(a, "cannot open archive"));
    }
    Ok(())
}

fn read_entry_from_lib(e: *mut ArchiveEntry, raw_bid: bool, raw_name: &str) -> Entry {
    let mut p = cstr_ptr(unsafe { archive_entry_pathname_utf8(e) });
    if p.is_empty() {
        p = cstr_ptr(unsafe { archive_entry_pathname(e) });
    }
    if raw_bid && (p.is_empty() || p == "data") {
        p = raw_name.to_owned();
    }
    let size = if unsafe { archive_entry_size_is_set(e) } != 0 {
        unsafe { archive_entry_size(e) }.max(0)
    } else {
        0
    };
    let mtime = if unsafe { archive_entry_mtime_is_set(e) } != 0 {
        unsafe { archive_entry_mtime(e) }
    } else {
        0
    };
    let mode = unsafe { archive_entry_mode(e) };
    let ft = unsafe { archive_entry_filetype(e) };
    let mut symlink = cstr_ptr(unsafe { archive_entry_symlink_utf8(e) });
    if symlink.is_empty() {
        symlink = cstr_ptr(unsafe { archive_entry_symlink(e) });
    }
    Entry {
        path: p,
        size,
        mtime,
        mode,
        is_dir: ft == AE_IFDIR,
        is_symlink: ft == AE_IFLNK,
        is_encrypted: unsafe { archive_entry_is_encrypted(e) } != 0,
        symlink,
    }
}

// ---- list ------------------------------------------------------------------

pub fn list_archive(archive_path: &str, ctx: &OpContext) -> ListResult {
    let mut out = ListResult { ok: false, code: ErrorCode::General.as_i32(), error: String::new(), entries: Vec::new(), total_size: 0 };
    let Ok(a) = ReadArchive::new() else {
        out.error = "out of memory".into();
        return out;
    };
    if let Err(e) = open_reader_raw(a.0, Path::new(archive_path)) {
        out.code = classify_text(&e).as_i32();
        out.error = e;
        return out;
    }
    let mut e: *mut ArchiveEntry = std::ptr::null_mut();
    let raw_name = derived_single_name(archive_path);
    let mut idx: u32 = 0;
    loop {
        let r = unsafe { archive_read_next_header(a.0, &mut e) };
        if r == ARCHIVE_EOF {
            break;
        }
        if r < ARCHIVE_WARN {
            let msg = aerr(a.0, "corrupt or unsupported archive");
            out.code = classify_text(&msg).as_i32();
            out.error = msg;
            return out;
        }
        let raw_bid = unsafe { archive_format(a.0) } == ARCHIVE_FORMAT_RAW;
        let en = read_entry_from_lib(e, raw_bid, &raw_name);
        out.total_size += en.size.max(0) as u64;
        idx += 1;
        ctx.emit(Progress { entry_index: idx, entry_count: 0, bytes_done: out.total_size, bytes_total: out.total_size, current: en.path.clone() });
        out.entries.push(en);
        if ctx.cancelled() {
            out.error = "Cancelled".into();
            return out;
        }
    }
    if out.entries.is_empty() {
        out.code = ErrorCode::Unsupported.as_i32();
        out.error = "Unrecognized archive format (empty or not an archive)".into();
        return out;
    }
    out.ok = true;
    out.code = 0;
    out
}

// ---- metadata helpers ------------------------------------------------------

fn system_time_to_unix(t: SystemTime) -> i64 {
    t.duration_since(UNIX_EPOCH).map(|d| d.as_secs() as i64).unwrap_or(0)
}

fn file_mtime(path: &Path) -> i64 {
    fs::symlink_metadata(path).ok().and_then(|m| m.modified().ok()).map(system_time_to_unix).unwrap_or(0)
}

fn file_mode(path: &Path, follow: bool) -> u32 {
    let meta = if follow { fs::metadata(path) } else { fs::symlink_metadata(path) };
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        meta.map(|m| m.permissions().mode() & 0o7777).unwrap_or(0o644)
    }
    #[cfg(not(unix))]
    {
        meta.map(|m| if m.is_dir() { 0o755 } else { 0o644 }).unwrap_or(0o644)
    }
}

pub fn apply_metadata(target: &Path, mode: u32, mtime: i64, perms: bool, times: bool) {
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        if perms {
            let bits = mode & 0o777;
            if bits != 0 {
                let _ = fs::set_permissions(target, fs::Permissions::from_mode(bits));
            }
        }
        if times && mtime > 0 {
            let c = path_cstring(target);
            let ts = [
                libc::timespec { tv_sec: mtime as libc::time_t, tv_nsec: 0 },
                libc::timespec { tv_sec: mtime as libc::time_t, tv_nsec: 0 },
            ];
            unsafe {
                libc::utimensat(libc::AT_FDCWD, c.as_ptr(), ts.as_ptr(), libc::AT_SYMLINK_NOFOLLOW);
            }
        }
    }
    #[cfg(not(unix))]
    {
        let _ = (target, mode, mtime, perms, times);
    }
}

fn exists_no_follow(p: &Path) -> bool {
    fs::symlink_metadata(p).is_ok()
}

/// Resolve a conflicting target according to the overwrite policy.
/// Returns None when the entry should be skipped.
pub fn prepare_target(target: &Path, size: u64, configured: OverwritePolicy, ctx: &OpContext) -> Option<PathBuf> {
    if !exists_no_follow(target) {
        return Some(target.to_path_buf());
    }
    let policy = ctx.resolve_overwrite(&target.to_string_lossy(), size, configured);
    match policy {
        OverwritePolicy::Skip | OverwritePolicy::Ask => None,
        OverwritePolicy::Rename => Some(unique_name_utf8(target)),
        OverwritePolicy::Overwrite => {
            let _ = fs::remove_dir_all(target).or_else(|_| fs::remove_file(target));
            Some(target.to_path_buf())
        }
    }
}

struct DeferredDir {
    path: PathBuf,
    mode: u32,
    mtime: i64,
}

fn finish_dirs(dirs: &[DeferredDir], opts: &ExtractOptions) {
    for d in dirs.iter().rev() {
        apply_metadata(&d.path, d.mode, d.mtime, opts.preserve_permissions, opts.preserve_mtime);
    }
}

// ---- extract (libarchive path) ---------------------------------------------

pub fn extract(
    archive_path: &str,
    opts: &ExtractOptions,
    pre_total: u64,
    pre_count: u32,
    ctx: &OpContext,
) -> Result<ResultInfo> {
    let dest = if opts.destination.as_os_str().is_empty() { PathBuf::from(".") } else { opts.destination.clone() };
    fs::create_dir_all(&dest).map_err(|e| FreerarError::general(format!("cannot create destination: {e}")))?;

    let a = ReadArchive::new()?;
    if let Err(e) = open_reader_raw(a.0, Path::new(archive_path)) {
        return Err(FreerarError::new(classify_text(&e), e));
    }

    let mut res = ResultInfo { ok: true, cancelled: false, code: 0, error: String::new(), entries: 0, skipped: 0, bytes: 0 };
    let mut dirs: Vec<DeferredDir> = Vec::new();
    let mut bytes_done: u64 = 0;
    let mut idx: u32 = 0;
    let mut e: *mut ArchiveEntry = std::ptr::null_mut();
    let mut buf = vec![0u8; 64 * 1024];
    let raw_name = derived_single_name(archive_path);
    let mut saw_header = false;

    let emit = |idx: u32, bytes_done: u64, name: &str, ctx: &OpContext| {
        ctx.emit(Progress {
            entry_index: idx,
            entry_count: pre_count,
            bytes_done,
            bytes_total: pre_total.max(bytes_done),
            current: name.to_owned(),
        });
    };

    loop {
        let r = unsafe { archive_read_next_header(a.0, &mut e) };
        if r == ARCHIVE_EOF {
            break;
        }
        if r < ARCHIVE_WARN {
            let msg = aerr(a.0, "corrupt or unsupported archive");
            return Err(FreerarError::new(classify_text(&msg), msg));
        }
        saw_header = true;
        let raw_bid = unsafe { archive_format(a.0) } == ARCHIVE_FORMAT_RAW;
        let raw_path = if raw_bid {
            raw_name.clone()
        } else {
            let mut p = cstr_ptr(unsafe { archive_entry_pathname_utf8(e) });
            if p.is_empty() {
                p = cstr_ptr(unsafe { archive_entry_pathname(e) });
            }
            p
        };
        let Some(clean) = crate::security::sanitize_entry_path(&raw_path) else {
            res.skipped += 1;
            continue;
        };
        if !crate::security::matches_any(&opts.include_patterns, &clean) {
            continue;
        }
        if opts.limits.max_entries > 0 && res.entries as u64 >= opts.limits.max_entries {
            return Err(FreerarError::blocked(format!(
                "Extraction blocked: entry limit reached ({})",
                opts.limits.max_entries
            )));
        }
        idx += 1;
        let size_i = if unsafe { archive_entry_size_is_set(e) } != 0 { unsafe { archive_entry_size(e) }.max(0) } else { 0 };
        let esize = size_i as u64;
        let ft = unsafe { archive_entry_filetype(e) };
        let mode = unsafe { archive_entry_mode(e) };
        let mtime = if unsafe { archive_entry_mtime_is_set(e) } != 0 { unsafe { archive_entry_mtime(e) } } else { 0 };
        let target = clean_path_join(&dest, &clean);

        if ft == AE_IFDIR {
            fs::create_dir_all(&target).map_err(|e| FreerarError::general(format!("cannot create directory {}: {e}", target.display())))?;
            dirs.push(DeferredDir { path: target, mode, mtime });
            res.entries += 1;
            emit(idx, bytes_done, &clean, ctx);
            if ctx.cancelled() {
                return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
            }
            continue;
        }
        if !raw_bid && unsafe { archive_entry_is_encrypted(e) } != 0 {
            return Err(FreerarError::bad_password(
                "This archive is encrypted; FreeRAR can decrypt ZIP/JAR archives (AES/ZipCrypto). For other formats extract with 7z/unrar first.",
            ));
        }

        let mut sl = cstr_ptr(unsafe { archive_entry_symlink_utf8(e) });
        if sl.is_empty() {
            sl = cstr_ptr(unsafe { archive_entry_symlink(e) });
        }
        let hl = cstr_ptr(unsafe { archive_entry_hardlink(e) });

        if ft == AE_IFLNK && !sl.is_empty() {
            if opts.no_symlinks || !crate::security::symlink_stays_inside(&clean, &sl) {
                res.skipped += 1;
                continue;
            }
            if let Some(parent) = target.parent() {
                fs::create_dir_all(parent).ok();
            }
            let Some(prepared) = prepare_target(&target, 0, opts.overwrite, ctx) else {
                res.skipped += 1;
                continue;
            };
            #[cfg(unix)]
            let link_ok = std::os::unix::fs::symlink(&sl, &prepared).is_ok();
            #[cfg(windows)]
            let link_ok = std::os::windows::fs::symlink_file(&sl, &prepared).is_ok();
            if !link_ok {
                res.skipped += 1;
                continue;
            }
            res.entries += 1;
            emit(idx, bytes_done, &clean, ctx);
            if ctx.cancelled() {
                return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
            }
            continue;
        }

        if !hl.is_empty() {
            let Some(link_clean) = crate::security::sanitize_entry_path(&hl) else {
                res.skipped += 1;
                continue;
            };
            let link_target = clean_path_join(&dest, &link_clean);
            if !link_target.exists() {
                res.skipped += 1;
                continue;
            }
            if let Some(parent) = target.parent() {
                fs::create_dir_all(parent).ok();
            }
            let Some(prepared) = prepare_target(&target, 0, opts.overwrite, ctx) else {
                res.skipped += 1;
                continue;
            };
            if fs::hard_link(&link_target, &prepared).is_err() {
                res.skipped += 1;
                continue;
            }
            res.entries += 1;
            emit(idx, bytes_done, &clean, ctx);
            continue;
        }

        // Regular file.
        if opts.limits.max_file_bytes > 0 && esize > opts.limits.max_file_bytes {
            return Err(FreerarError::blocked(format!(
                "Extraction blocked: {clean} exceeds the single-file size limit"
            )));
        }
        if opts.limits.max_total_bytes > 0 && res.bytes + esize > opts.limits.max_total_bytes {
            return Err(FreerarError::blocked("Extraction blocked: total extracted size limit reached"));
        }
        if let Some(parent) = target.parent() {
            fs::create_dir_all(parent).map_err(|e| FreerarError::general(format!("cannot create directory for {clean}: {e}")))?;
        }
        let Some(prepared) = prepare_target(&target, esize, opts.overwrite, ctx) else {
            res.skipped += 1;
            continue;
        };
        let mut file = OpenOptions::new().write(true).create(true).truncate(true).open(&prepared).map_err(|e| {
            FreerarError::general(format!("cannot write: {}: {e}", prepared.display()))
        })?;
        let mut entry_bytes: u64 = 0;
        let mut failed: Option<FreerarError> = None;
        let mut cancelled = false;
        loop {
            let n = unsafe { archive_read_data(a.0, buf.as_mut_ptr() as *mut c_void, buf.len()) };
            if n < 0 {
                let msg = aerr(a.0, "error reading archive data");
                failed = Some(FreerarError::new(classify_text(&msg), msg));
                break;
            }
            if n == 0 {
                break;
            }
            let n = n as usize;
            if let Err(e) = file.write_all(&buf[..n]) {
                failed = Some(FreerarError::general(format!("error writing: {}: {e}", prepared.display())));
                break;
            }
            entry_bytes += n as u64;
            bytes_done += n as u64;
            if opts.limits.max_file_bytes > 0 && entry_bytes > opts.limits.max_file_bytes {
                failed = Some(FreerarError::blocked(format!("Extraction blocked: {clean} exceeds the single-file size limit")));
                break;
            }
            if opts.limits.max_total_bytes > 0 && res.bytes + entry_bytes > opts.limits.max_total_bytes {
                failed = Some(FreerarError::blocked("Extraction blocked: total extracted size limit reached"));
                break;
            }
            emit(idx, bytes_done, &clean, ctx);
            if ctx.cancelled() {
                cancelled = true;
                break;
            }
        }
        drop(file);
        if cancelled {
            let _ = fs::remove_file(&prepared);
            return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
        }
        if let Some(err) = failed {
            let _ = fs::remove_file(&prepared);
            return Err(err);
        }
        res.bytes += entry_bytes;
        apply_metadata(&prepared, mode, mtime, opts.preserve_permissions, opts.preserve_mtime);
        res.entries += 1;
        emit(idx, bytes_done, &clean, ctx);
        if ctx.cancelled() {
            return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
        }
    }

    if !saw_header {
        return Err(FreerarError::unsupported("Unrecognized archive format (empty or not an archive)"));
    }
    finish_dirs(&dirs, opts);
    Ok(res)
}

// ---- test (libarchive path) ------------------------------------------------

pub fn test(archive_path: &str, pre_total: u64, pre_count: u32, ctx: &OpContext) -> Result<ResultInfo> {
    let a = ReadArchive::new()?;
    if let Err(e) = open_reader_raw(a.0, Path::new(archive_path)) {
        return Err(FreerarError::new(classify_text(&e), e));
    }
    let mut res = ResultInfo { ok: true, cancelled: false, code: 0, error: String::new(), entries: 0, skipped: 0, bytes: 0 };
    let mut e: *mut ArchiveEntry = std::ptr::null_mut();
    let mut buf = vec![0u8; 64 * 1024];
    let mut done: u64 = 0;
    let mut idx: u32 = 0;
    let mut saw_header = false;
    let raw_name = derived_single_name(archive_path);
    loop {
        let r = unsafe { archive_read_next_header(a.0, &mut e) };
        if r == ARCHIVE_EOF {
            break;
        }
        if r < ARCHIVE_WARN {
            let msg = aerr(a.0, "corrupt archive");
            return Err(FreerarError::new(classify_text(&msg), msg));
        }
        saw_header = true;
        let raw_bid = unsafe { archive_format(a.0) } == ARCHIVE_FORMAT_RAW;
        let mut name = cstr_ptr(unsafe { archive_entry_pathname_utf8(e) });
        if name.is_empty() {
            name = cstr_ptr(unsafe { archive_entry_pathname(e) });
        }
        if raw_bid && (name.is_empty() || name == "data") {
            name = raw_name.clone();
        }
        if unsafe { archive_entry_is_encrypted(e) } != 0 && !raw_bid {
            return Err(FreerarError::bad_password(format!(
                "{name}: this archive is encrypted; FreeRAR can only decrypt ZIP/JAR archives (AES/ZipCrypto)"
            )));
        }
        idx += 1;
        loop {
            let n = unsafe { archive_read_data(a.0, buf.as_mut_ptr() as *mut c_void, buf.len()) };
            if n < 0 {
                let msg = format!("{name}: {}", aerr(a.0, "data check failed"));
                return Err(FreerarError::new(classify_text(&msg), msg));
            }
            if n == 0 {
                break;
            }
            done += n as u64;
            res.bytes = done;
            ctx.emit(Progress { entry_index: idx, entry_count: pre_count, bytes_done: done, bytes_total: pre_total.max(done), current: name.clone() });
            if ctx.cancelled() {
                return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: 0, bytes: res.bytes });
            }
        }
        res.entries += 1;
    }
    if !saw_header {
        return Err(FreerarError::unsupported("Unrecognized archive format (empty or not an archive)"));
    }
    Ok(res)
}

// ---- create (libarchive path) ----------------------------------------------

fn set_format_option(a: *mut Archive, module: &str, key: &str, value: &str) {
    let m = to_cstring(module);
    let k = to_cstring(key);
    let v = to_cstring(value);
    unsafe {
        archive_write_set_format_option(a, m.as_ptr(), k.as_ptr(), v.as_ptr());
    }
}

fn set_filter_option(a: *mut Archive, key: &str, value: &str) {
    let k = to_cstring(key);
    let v = to_cstring(value);
    unsafe {
        archive_write_set_filter_option(a, std::ptr::null(), k.as_ptr(), v.as_ptr());
    }
}

pub fn create(
    archive_path: &str,
    items: &[CreateItem],
    opts: &CreateOptions,
    ctx: &OpContext,
) -> Result<ResultInfo> {
    if archive_path.is_empty() {
        return Err(FreerarError::general("no output archive path"));
    }
    let total_bytes: u64 = items
        .iter()
        .filter(|i| !matches!(i.source, CreateSource::Dir) && !matches!(i.source, CreateSource::Symlink(_)))
        .map(|i| i.size)
        .sum();
    let ticks = std::time::SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_nanos()).unwrap_or(0);
    let tmp_path = format!("{archive_path}.part-{ticks}");
    let out_path = PathBuf::from(archive_path);
    let tmp_fs = PathBuf::from(&tmp_path);

    let a = WriteArchive::new()?;
    let level = opts.level.clamp(0, 9);
    let lvl = level.to_string();
    unsafe {
        match opts.format {
            FormatId::SevenZip => {
                archive_write_set_format_7zip(a.0);
                if level == 0 {
                    set_format_option(a.0, "7zip", "compression", "store");
                } else {
                    set_format_option(a.0, "7zip", "compression", "lzma2");
                    set_format_option(a.0, "7zip", "compression-level", &lvl);
                }
            }
            FormatId::Zip | FormatId::Jar => {
                archive_write_set_format_zip(a.0);
                if level == 0 {
                    set_format_option(a.0, "zip", "compression", "store");
                } else {
                    set_format_option(a.0, "zip", "compression", "deflate");
                    set_format_option(a.0, "zip", "compression-level", &lvl);
                }
            }
            FormatId::Tar => {
                archive_write_set_format_pax_restricted(a.0);
            }
            FormatId::TarGz => {
                archive_write_set_format_pax_restricted(a.0);
                archive_write_add_filter_gzip(a.0);
                set_filter_option(a.0, "compression-level", &lvl);
            }
            FormatId::TarXz => {
                archive_write_set_format_pax_restricted(a.0);
                archive_write_add_filter_xz(a.0);
                set_filter_option(a.0, "compression-level", &lvl);
            }
            FormatId::TarBz2 => {
                archive_write_set_format_pax_restricted(a.0);
                archive_write_add_filter_bzip2(a.0);
                set_filter_option(a.0, "compression-level", &lvl);
            }
            FormatId::TarZst => {
                archive_write_set_format_pax_restricted(a.0);
                archive_write_add_filter_zstd(a.0);
                set_filter_option(a.0, "compression-level", &lvl);
            }
            FormatId::TarLz4 => {
                archive_write_set_format_pax_restricted(a.0);
                archive_write_add_filter_lz4(a.0);
                set_filter_option(a.0, "compression-level", &lvl);
            }
            FormatId::Gz => {
                archive_write_set_format_raw(a.0);
                archive_write_add_filter_gzip(a.0);
                set_filter_option(a.0, "compression-level", &lvl);
            }
            FormatId::Bz2 => {
                archive_write_set_format_raw(a.0);
                archive_write_add_filter_bzip2(a.0);
                set_filter_option(a.0, "compression-level", &lvl);
            }
            FormatId::Xz => {
                archive_write_set_format_raw(a.0);
                archive_write_add_filter_xz(a.0);
                set_filter_option(a.0, "compression-level", &lvl);
            }
            FormatId::Zst => {
                archive_write_set_format_raw(a.0);
                archive_write_add_filter_zstd(a.0);
                set_filter_option(a.0, "compression-level", &lvl);
            }
            FormatId::Lz4 => {
                archive_write_set_format_raw(a.0);
                archive_write_add_filter_lz4(a.0);
                set_filter_option(a.0, "compression-level", &lvl);
            }
            FormatId::Cpio => {
                archive_write_set_format_cpio_newc(a.0);
            }
            FormatId::Ar => {
                archive_write_set_format_ar_svr4(a.0);
            }
            FormatId::Iso => {
                archive_write_set_format_iso9660(a.0);
            }
            FormatId::Xar => {
                archive_write_set_format_xar(a.0);
            }
            FormatId::Fr => {
                // .fr archives are created by the native engine in ops::create;
                // this keeps the match exhaustive.
                archive_write_set_format_pax_restricted(a.0);
            }
        }
    }

    // Open output.
    #[cfg(unix)]
    let open_r = {
        let c = path_cstring(&tmp_fs);
        unsafe { archive_write_open_filename(a.0, c.as_ptr()) }
    };
    #[cfg(windows)]
    let open_r = {
        let w = path_wide(&tmp_fs);
        unsafe { archive_write_open_filename_w(a.0, w.as_ptr()) }
    };
    if open_r != ARCHIVE_OK {
        return Err(FreerarError::general(aerr(a.0, "cannot open output file")));
    }

    let mut res = ResultInfo { ok: true, cancelled: false, code: 0, error: String::new(), entries: 0, skipped: 0, bytes: 0 };
    let mut bytes_done: u64 = 0;
    let mut idx: u32 = 0;
    let total_entries = items.len() as u32;
    let mut buf = vec![0u8; 64 * 1024];
    let result: Result<()> = (|| {
        for it in items {
            idx += 1;
            let mut name = it.name.clone();
            let mut perm = it.mode & 0o777;
            if perm == 0 {
                perm = 0o644;
            }
            let mut mtime = it.mtime;
            let e = unsafe { archive_entry_new() };
            if e.is_null() {
                return Err(FreerarError::general("out of memory"));
            }
            let cleanup_entry = |e: *mut ArchiveEntry| unsafe { archive_entry_free(e) };
            let cname = to_cstring(&name);
            unsafe {
                archive_entry_set_pathname_utf8(e, cname.as_ptr());
                archive_entry_set_perm(e, perm);
                archive_entry_set_mtime(e, mtime, 0);
            }
            let mut write_res: c_int;
            match &it.source {
                CreateSource::Synthetic(data) => {
                    unsafe {
                        archive_entry_set_filetype(e, AE_IFREG);
                        archive_entry_set_size(e, data.len() as i64);
                        archive_entry_set_mtime(e, std::time::SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs() as i64).unwrap_or(0), 0);
                    }
                    write_res = unsafe { archive_write_header(a.0, e) };
                    if write_res >= ARCHIVE_WARN && !data.is_empty() {
                        let w = unsafe { archive_write_data(a.0, data.as_ptr() as *const c_void, data.len()) };
                        if w < 0 || w as usize != data.len() {
                            cleanup_entry(e);
                            return Err(FreerarError::general(aerr(a.0, "error writing data")));
                        }
                        bytes_done += data.len() as u64;
                    }
                    cleanup_entry(e);
                }
                CreateSource::Dir => {
                    if !name.ends_with('/') {
                        name.push('/');
                        let cn = to_cstring(&name);
                        unsafe { archive_entry_set_pathname_utf8(e, cn.as_ptr()) };
                    }
                    unsafe {
                        archive_entry_set_filetype(e, AE_IFDIR);
                        archive_entry_set_perm(e, if it.mode & 0o777 == 0 { 0o755 } else { it.mode & 0o777 });
                        archive_entry_set_size(e, 0);
                    }
                    write_res = unsafe { archive_write_header(a.0, e) };
                    cleanup_entry(e);
                }
                CreateSource::Symlink(target) => {
                    let ct = to_cstring(target);
                    let _ = (&mut name, &mut perm, &mut mtime);
                    unsafe {
                        archive_entry_set_filetype(e, AE_IFLNK);
                        archive_entry_set_perm(e, 0o777);
                        archive_entry_set_symlink_utf8(e, ct.as_ptr());
                        archive_entry_set_size(e, 0);
                    }
                    write_res = unsafe { archive_write_header(a.0, e) };
                    cleanup_entry(e);
                }
                CreateSource::File(path) => {
                    if it.size > u64::MAX / 2 {
                        cleanup_entry(e);
                        return Err(FreerarError::general("file too large"));
                    }
                    let mut file = File::open(path).map_err(|er| {
                        cleanup_entry(e);
                        FreerarError::general(format!("cannot open {}: {er}", path.display()))
                    })?;
                    unsafe {
                        archive_entry_set_filetype(e, AE_IFREG);
                        archive_entry_set_size(e, it.size as i64);
                    }
                    write_res = unsafe { archive_write_header(a.0, e) };
                    if write_res >= ARCHIVE_WARN {
                        let mut written: u64 = 0;
                        loop {
                            match file.read(&mut buf) {
                                Ok(0) => break,
                                Ok(n) => {
                                    let w = unsafe { archive_write_data(a.0, buf.as_ptr() as *const c_void, n) };
                                    if w < 0 {
                                        cleanup_entry(e);
                                        return Err(FreerarError::general(aerr(a.0, "error writing data")));
                                    }
                                    written += n as u64;
                                    bytes_done += n as u64;
                                    ctx.emit(Progress { entry_index: idx, entry_count: total_entries, bytes_done, bytes_total: total_bytes.max(bytes_done), current: name.clone() });
                                    if ctx.cancelled() {
                                        cleanup_entry(e);
                                        return Err(FreerarError::general("Cancelled"));
                                    }
                                }
                                Err(er) => {
                                    cleanup_entry(e);
                                    return Err(FreerarError::general(format!("read error: {er}")));
                                }
                            }
                        }
                        // Pad if the file shrank while being read.
                        if written < it.size {
                            let zeros = vec![0u8; 64 * 1024];
                            let mut remaining = it.size - written;
                            while remaining > 0 {
                                let step = remaining.min(zeros.len() as u64) as usize;
                                if unsafe { archive_write_data(a.0, zeros.as_ptr() as *const c_void, step) } < 0 {
                                    cleanup_entry(e);
                                    return Err(FreerarError::general(aerr(a.0, "error writing data")));
                                }
                                remaining -= step as u64;
                                bytes_done += step as u64;
                            }
                        }
                    }
                    cleanup_entry(e);
                }
            }
            if write_res < ARCHIVE_WARN {
                return Err(FreerarError::general(aerr(a.0, "cannot write header")));
            }
            res.entries += 1;
            ctx.emit(Progress { entry_index: idx, entry_count: total_entries, bytes_done, bytes_total: total_bytes.max(bytes_done), current: name.clone() });
            if ctx.cancelled() {
                return Err(FreerarError::general("Cancelled"));
            }
            let _ = (&perm, &mtime);
        }
        let cr = unsafe { archive_write_close(a.0) };
        if cr < ARCHIVE_OK {
            return Err(FreerarError::general(aerr(a.0, "cannot finish archive")));
        }
        Ok(())
    })();

    if let Err(e) = result {
        unsafe {
            archive_write_close(a.0);
        }
        let _ = fs::remove_file(&tmp_fs);
        return Err(e);
    }
    drop(a);

    match fs::rename(&tmp_fs, &out_path) {
        Ok(()) => {}
        Err(_) => {
            #[cfg(windows)]
            {
                let _ = fs::remove_file(&out_path);
                if fs::rename(&tmp_fs, &out_path).is_ok() {
                    res.bytes = bytes_done;
                    return Ok(res);
                }
            }
            let _ = fs::remove_file(&tmp_fs);
            return Err(FreerarError::general("cannot move archive into place"));
        }
    }
    res.bytes = bytes_done;
    Ok(res)
}

// ---- helpers for read_entry / extract_entry_to -----------------------------

pub fn read_entry(
    archive_path: &str,
    entry_path: &str,
    max_bytes: u64,
    ctx: &OpContext,
) -> Result<(Vec<u8>, u64, bool, bool)> {
    let a = ReadArchive::new()?;
    if let Err(e) = open_reader_raw(a.0, Path::new(archive_path)) {
        return Err(FreerarError::new(classify_text(&e), e));
    }
    let want = entry_path.trim_end_matches('/');
    let raw_name = derived_single_name(archive_path);
    let mut e: *mut ArchiveEntry = std::ptr::null_mut();
    let mut buf = vec![0u8; 64 * 1024];
    let mut data = Vec::new();
    let mut full: u64 = 0;
    let mut found = false;
    let mut is_symlink = false;
    loop {
        let r = unsafe { archive_read_next_header(a.0, &mut e) };
        if r == ARCHIVE_EOF {
            break;
        }
        if r < ARCHIVE_WARN {
            let msg = aerr(a.0, "corrupt archive");
            return Err(FreerarError::new(classify_text(&msg), msg));
        }
        let raw_bid = unsafe { archive_format(a.0) } == ARCHIVE_FORMAT_RAW;
        let mut name = cstr_ptr(unsafe { archive_entry_pathname_utf8(e) });
        if name.is_empty() {
            name = cstr_ptr(unsafe { archive_entry_pathname(e) });
        }
        if raw_bid && (name.is_empty() || name == "data") {
            name = raw_name.clone();
        }
        let n = name.trim_end_matches('/');
        if name != entry_path && n != want {
            continue;
        }
        found = true;
        if unsafe { archive_entry_filetype(e) } == AE_IFDIR {
            return Err(FreerarError::general("Entry is a folder"));
        }
        is_symlink = unsafe { archive_entry_filetype(e) } == AE_IFLNK;
        if unsafe { archive_entry_is_encrypted(e) } != 0 && !raw_bid {
            return Err(FreerarError::bad_password(
                "This archive is encrypted; FreeRAR can only decrypt ZIP/JAR archives (AES/ZipCrypto)",
            ));
        }
        loop {
            let got = unsafe { archive_read_data(a.0, buf.as_mut_ptr() as *mut c_void, buf.len()) };
            if got < 0 {
                let msg = aerr(a.0, "error reading entry");
                return Err(FreerarError::new(classify_text(&msg), msg));
            }
            if got == 0 {
                break;
            }
            let g = got as usize;
            if (data.len() as u64) < max_bytes {
                let take = (g as u64).min(max_bytes - data.len() as u64) as usize;
                data.extend_from_slice(&buf[..take]);
            }
            full += g as u64;
            if ctx.cancelled() {
                return Err(FreerarError::general("Cancelled"));
            }
        }
        break;
    }
    if !found {
        return Err(FreerarError::general(format!("Entry not found: {entry_path}")));
    }
    Ok((data, full, full > max_bytes, is_symlink))
}

/// Simple time/name helper re-export used by ops listing conversions.
pub fn probe_list(archive_path: &str) -> ListResult {
    list_archive(archive_path, &OpContext::default())
}

/// Formats a row for the CLI table (kept here to reuse entry helpers).
pub fn describe_entry(e: &Entry) -> String {
    let size = if e.is_dir { String::new() } else { human_size(e.size.max(0) as u64) };
    let mut name = e.path.clone();
    if e.is_dir && !name.ends_with('/') {
        name.push('/');
    }
    if e.is_encrypted {
        name.push_str("  [encrypted]");
    }
    format!("{size:>10}  {:<16}  {:<10}  {}", format_time(e.mtime), mode_string(e.mode), name)
}

// Keep Seek and CreateItem/Options imports referenced when features vary.
#[allow(dead_code)]
fn _unused(f: &mut File) -> std::io::Result<u64> {
    f.seek(SeekFrom::Start(0))
}
