// FreeRAR core — high-level operations shared by the CLI and the FFI
// SPDX-License-Identifier: GPL-3.0-or-later

use std::fs;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use base64::Engine as _;
use sha2::{Digest, Sha256};

use crate::entry::Entry;
use crate::error::{ErrorCode, FreerarError, Result};
use crate::format::FormatId;
use crate::libarchive;
use crate::options::{
    CreateItem, CreateOptions, CreateSource, ExtractOptions, ListResult, OverwritePolicy,
    ReadEntryResult, ResultInfo, WriteCrypto,
};
use crate::secret::SecretString;
use crate::progress::{OpContext, Progress};
use crate::security::{matches_any, sanitize_entry_path, symlink_stays_inside, unique_name_utf8};
use crate::fr_native;
use crate::xar_native;
use crate::zip_native::{self, Status as ZipStatus};

fn zip_code(st: ZipStatus) -> ErrorCode {
    match st {
        ZipStatus::Ok => ErrorCode::Ok,
        ZipStatus::BadPassword => ErrorCode::BadPassword,
        ZipStatus::Corrupt => ErrorCode::Corrupt,
        ZipStatus::Unsupported => ErrorCode::Unsupported,
        ZipStatus::IoError => ErrorCode::General,
        ZipStatus::Cancelled => ErrorCode::General,
    }
}

fn now_secs() -> i64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs() as i64).unwrap_or(0)
}

fn path_mtime(p: &Path) -> i64 {
    fs::symlink_metadata(p)
        .ok()
        .and_then(|m| m.modified().ok())
        .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
        .map(|d| d.as_secs() as i64)
        .unwrap_or(0)
}

fn file_mode(p: &Path) -> u32 {
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        fs::symlink_metadata(p).map(|m| m.permissions().mode() & 0o777).unwrap_or(0o644)
    }
    #[cfg(not(unix))]
    {
        let _ = p;
        0o644
    }
}

// ---- list ------------------------------------------------------------------

/// List archive contents. ZIP archives (encrypted or not) go through the native
/// engine; everything else uses libarchive.
pub fn list(archive: &str, ctx: &OpContext) -> ListResult {
    let path = Path::new(archive);
    if zip_native::looks_like_zip(path) {
        let mut zes = Vec::new();
        match zip_native::read_directory(path, &mut zes) {
            Ok(ZipStatus::Ok) => {
                let mut out = ListResult { ok: true, code: 0, error: String::new(), entries: Vec::new(), total_size: 0 };
                let mut idx: u32 = 0;
                for ze in &zes {
                    let mut mode = ze.unix_mode();
                    if mode == 0 {
                        mode = if ze.is_dir() {
                            0o040755
                        } else if ze.is_symlink() {
                            0o120777
                        } else {
                            0o100644
                        };
                    }
                    let en = Entry {
                        path: ze.name.clone(),
                        size: ze.uncomp_size as i64,
                        mtime: zip_native::dos_to_unix(ze.dos_date, ze.dos_time),
                        mode,
                        is_dir: ze.is_dir(),
                        is_symlink: ze.is_symlink(),
                        is_encrypted: ze.encrypted,
                        symlink: String::new(),
                    };
                    out.total_size += ze.uncomp_size;
                    idx += 1;
                    ctx.emit(Progress { entry_index: idx, entry_count: 0, bytes_done: out.total_size, bytes_total: out.total_size, current: en.path.clone() });
                    out.entries.push(en);
                    if ctx.cancelled() {
                        out.ok = false;
                        out.code = ErrorCode::General.as_i32();
                        out.error = "Cancelled".into();
                        return out;
                    }
                }
                return out;
            }
            Ok(ZipStatus::Unsupported) | Ok(ZipStatus::IoError) => {} // fall through to libarchive
            Ok(st) => {
                return ListResult { ok: false, code: zip_code(st).as_i32(), error: "cannot read ZIP directory".into(), entries: Vec::new(), total_size: 0 };
            }
            Err((st, msg)) => {
                return ListResult { ok: false, code: zip_code(st).as_i32(), error: msg, entries: Vec::new(), total_size: 0 };
            }
        }
    }
    if fr_native::looks_like_fr(path) {
        match fr_native::read_archive(path) {
            Ok(arch) => {
                let mut out = fr_native::list_result(&arch);
                let mut idx: u32 = 0;
                for en in &out.entries {
                    idx += 1;
                    ctx.emit(Progress { entry_index: idx, entry_count: 0, bytes_done: out.total_size, bytes_total: out.total_size, current: en.path.clone() });
                    if ctx.cancelled() {
                        out.ok = false;
                        out.code = ErrorCode::General.as_i32();
                        out.error = "Cancelled".into();
                        return out;
                    }
                }
                return out;
            }
            Err(e) => {
                return ListResult { ok: false, code: e.code.as_i32(), error: e.message, entries: Vec::new(), total_size: 0 };
            }
        }
    }
    if xar_native::looks_like_xar(path) {
        match xar_native::read_archive(path) {
            Ok(arch) => {
                let mut out = xar_native::list_result(&arch);
                let mut idx: u32 = 0;
                for en in &out.entries {
                    idx += 1;
                    ctx.emit(Progress { entry_index: idx, entry_count: 0, bytes_done: out.total_size, bytes_total: out.total_size, current: en.path.clone() });
                    if ctx.cancelled() {
                        out.ok = false;
                        out.code = ErrorCode::General.as_i32();
                        out.error = "Cancelled".into();
                        return out;
                    }
                }
                return out;
            }
            Err(e) => {
                return ListResult { ok: false, code: e.code.as_i32(), error: e.message, entries: Vec::new(), total_size: 0 };
            }
        }
    }
    libarchive::list_archive(archive, ctx)
}

// ---- extract (encrypted ZIP path) -------------------------------------------

fn extract_zip_native(archive: &str, opts: &ExtractOptions, ctx: &OpContext) -> Result<ResultInfo> {
    let dest = if opts.destination.as_os_str().is_empty() { PathBuf::from(".") } else { opts.destination.clone() };
    fs::create_dir_all(&dest).map_err(|e| FreerarError::general(format!("cannot create destination: {e}")))?;
    let path = Path::new(archive);
    let mut entries: Vec<zip_native::Entry> = Vec::new();
    match zip_native::read_directory(path, &mut entries) {
        Ok(ZipStatus::Ok) => {}
        Ok(st) => return Err(FreerarError::new(zip_code(st), st.message("cannot read ZIP directory"))),
        Err((st, msg)) => return Err(FreerarError::new(zip_code(st), msg)),
    }
    let total_bytes: u64 = entries.iter().filter(|z| !z.is_dir()).map(|z| z.uncomp_size).sum();
    let total_entries = entries.len() as u32;
    let password = opts.password.as_ref().map(|s| s.as_str()).unwrap_or("");
    let mut res = ResultInfo { ok: true, cancelled: false, code: 0, error: String::new(), entries: 0, skipped: 0, bytes: 0 };
    let mut dirs: Vec<(PathBuf, u32, i64)> = Vec::new();
    let mut bytes_done: u64 = 0;
    let mut idx: u32 = 0;

    for ze in &entries {
        let Some(clean) = sanitize_entry_path(&ze.name) else {
            res.skipped += 1;
            continue;
        };
        if !matches_any(&opts.include_patterns, &clean) {
            continue;
        }
        if opts.limits.max_entries > 0 && res.entries as u64 >= opts.limits.max_entries {
            return Err(FreerarError::blocked(format!(
                "Extraction blocked: entry limit reached ({})",
                opts.limits.max_entries
            )));
        }
        let target = crate::security::clean_path_join(&dest, &clean);
        let mtime = zip_native::dos_to_unix(ze.dos_date, ze.dos_time);
        let mode = ze.unix_mode();
        if ze.is_dir() {
            fs::create_dir_all(&target).map_err(|e| FreerarError::general(format!("cannot create directory {}: {e}", target.display())))?;
            dirs.push((target, mode, mtime));
            res.entries += 1;
            idx += 1;
            ctx.emit(Progress { entry_index: idx, entry_count: total_entries, bytes_done, bytes_total: total_bytes.max(bytes_done), current: clean.clone() });
            if ctx.cancelled() {
                return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
            }
            continue;
        }
        if opts.limits.max_file_bytes > 0 && ze.uncomp_size > opts.limits.max_file_bytes {
            return Err(FreerarError::blocked(format!("Extraction blocked: {clean} exceeds the single-file size limit")));
        }
        if opts.limits.max_total_bytes > 0 && res.bytes + ze.uncomp_size > opts.limits.max_total_bytes {
            return Err(FreerarError::blocked("Extraction blocked: total extracted size limit reached"));
        }
        if ze.is_symlink() {
            if opts.no_symlinks {
                res.skipped += 1;
                continue;
            }
            let mut link_target: Vec<u8> = Vec::new();
            let mut too_big = false;
            let (st, err) = zip_native::extract_entry(path, ze, password, &mut |d| {
                if link_target.len() + d.len() > 4096 {
                    too_big = true;
                    return false;
                }
                link_target.extend_from_slice(d);
                true
            });
            if st == ZipStatus::Cancelled && too_big {
                res.skipped += 1;
                continue;
            }
            if st != ZipStatus::Ok {
                return Err(FreerarError::new(zip_code(st), err));
            }
            let target_text = String::from_utf8_lossy(&link_target).into_owned();
            if !symlink_stays_inside(&clean, &target_text) {
                res.skipped += 1;
                continue;
            }
            if let Some(parent) = target.parent() {
                fs::create_dir_all(parent).ok();
            }
            let Some(prepared) = libarchive::prepare_target(&target, 0, opts.overwrite, ctx) else {
                res.skipped += 1;
                continue;
            };
            #[cfg(unix)]
            let ok = std::os::unix::fs::symlink(&target_text, &prepared).is_ok();
            #[cfg(windows)]
            let ok = std::os::windows::fs::symlink_file(&target_text, &prepared).is_ok();
            if !ok {
                res.skipped += 1;
                continue;
            }
            res.entries += 1;
            idx += 1;
            ctx.emit(Progress { entry_index: idx, entry_count: total_entries, bytes_done, bytes_total: total_bytes.max(bytes_done), current: clean.clone() });
            continue;
        }

        if let Some(parent) = target.parent() {
            fs::create_dir_all(parent).map_err(|e| FreerarError::general(format!("cannot create directory for {clean}: {e}")))?;
        }
        let Some(prepared) = libarchive::prepare_target(&target, ze.uncomp_size, opts.overwrite, ctx) else {
            res.skipped += 1;
            continue;
        };
        let mut file = fs::File::create(&prepared).map_err(|e| FreerarError::general(format!("cannot write: {}: {e}", prepared.display())))?;
        let mut write_failed = false;
        let mut cancelled = false;
        let (st, err) = zip_native::extract_entry(path, ze, password, &mut |d| {
            if write_failed {
                return false;
            }
            if file.write_all(d).is_err() {
                write_failed = true;
                return false;
            }
            bytes_done += d.len() as u64;
            true
        });
        drop(file);
        if write_failed {
            let _ = fs::remove_file(&prepared);
            return Err(FreerarError::general(format!("error writing: {}", prepared.display())));
        }
        if st == ZipStatus::Cancelled {
            cancelled = true;
        }
        if st != ZipStatus::Ok {
            let _ = fs::remove_file(&prepared);
            if cancelled && st == ZipStatus::Cancelled && ctx.cancelled() {
                return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
            }
            return Err(FreerarError::new(zip_code(st), err));
        }
        libarchive::apply_metadata(&prepared, if mode == 0 { 0o644 } else { mode }, mtime, opts.preserve_permissions, opts.preserve_mtime);
        res.bytes += ze.uncomp_size;
        res.entries += 1;
        idx += 1;
        ctx.emit(Progress { entry_index: idx, entry_count: total_entries, bytes_done, bytes_total: total_bytes.max(bytes_done), current: clean.clone() });
        if ctx.cancelled() {
            return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
        }
    }
    for (p, mode, mtime) in dirs.iter().rev() {
        libarchive::apply_metadata(p, if *mode == 0 { 0o755 } else { *mode }, *mtime, opts.preserve_permissions, opts.preserve_mtime);
    }
    Ok(res)
}

// ---- native XAR extract / test ---------------------------------------------

fn extract_xar_native(archive: &str, opts: &ExtractOptions, ctx: &OpContext) -> Result<ResultInfo> {
    let dest = if opts.destination.as_os_str().is_empty() { PathBuf::from(".") } else { opts.destination.clone() };
    fs::create_dir_all(&dest).map_err(|e| FreerarError::general(format!("cannot create destination: {e}")))?;
    let path = Path::new(archive);
    let arch = xar_native::read_archive(path)?;
    let total_bytes: u64 = arch.entries.iter().filter(|e| e.kind == xar_native::EntryKind::File).map(|e| e.size).sum();
    let total_entries = arch.entries.len() as u32;
    let mut res = ResultInfo { ok: true, cancelled: false, code: 0, error: String::new(), entries: 0, skipped: 0, bytes: 0 };
    let mut dirs: Vec<(PathBuf, u32, i64)> = Vec::new();
    let mut bytes_done: u64 = 0;
    let mut idx: u32 = 0;

    for ze in &arch.entries {
        let Some(clean) = sanitize_entry_path(&ze.name) else {
            res.skipped += 1;
            continue;
        };
        if !matches_any(&opts.include_patterns, &clean) {
            continue;
        }
        if opts.limits.max_entries > 0 && res.entries as u64 >= opts.limits.max_entries {
            return Err(FreerarError::blocked(format!(
                "Extraction blocked: entry limit reached ({})",
                opts.limits.max_entries
            )));
        }
        let target = crate::security::clean_path_join(&dest, &clean);
        match ze.kind {
            xar_native::EntryKind::Dir => {
                fs::create_dir_all(&target).map_err(|e| FreerarError::general(format!("cannot create directory {}: {e}", target.display())))?;
                dirs.push((target, ze.mode, ze.mtime));
                res.entries += 1;
                idx += 1;
                ctx.emit(Progress { entry_index: idx, entry_count: total_entries, bytes_done, bytes_total: total_bytes.max(bytes_done), current: clean.clone() });
                if ctx.cancelled() {
                    return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
                }
            }
            xar_native::EntryKind::Symlink => {
                if opts.no_symlinks || !symlink_stays_inside(&clean, &ze.link) {
                    res.skipped += 1;
                    continue;
                }
                if let Some(parent) = target.parent() {
                    fs::create_dir_all(parent).ok();
                }
                let Some(prepared) = libarchive::prepare_target(&target, 0, opts.overwrite, ctx) else {
                    res.skipped += 1;
                    continue;
                };
                #[cfg(unix)]
                let ok = std::os::unix::fs::symlink(&ze.link, &prepared).is_ok();
                #[cfg(windows)]
                let ok = std::os::windows::fs::symlink_file(&ze.link, &prepared).is_ok();
                if !ok {
                    res.skipped += 1;
                    continue;
                }
                res.entries += 1;
                idx += 1;
                ctx.emit(Progress { entry_index: idx, entry_count: total_entries, bytes_done, bytes_total: total_bytes.max(bytes_done), current: clean.clone() });
                if ctx.cancelled() {
                    return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
                }
            }
            _ => {
                if opts.limits.max_file_bytes > 0 && ze.size > opts.limits.max_file_bytes {
                    return Err(FreerarError::blocked(format!("Extraction blocked: {clean} exceeds the single-file size limit")));
                }
                if opts.limits.max_total_bytes > 0 && res.bytes + ze.size > opts.limits.max_total_bytes {
                    return Err(FreerarError::blocked("Extraction blocked: total extracted size limit reached"));
                }
                if let Some(parent) = target.parent() {
                    fs::create_dir_all(parent).map_err(|e| FreerarError::general(format!("cannot create directory for {clean}: {e}")))?;
                }
                let Some(prepared) = libarchive::prepare_target(&target, ze.size, opts.overwrite, ctx) else {
                    res.skipped += 1;
                    continue;
                };
                let mut file = fs::File::create(&prepared).map_err(|e| FreerarError::general(format!("cannot write: {}: {e}", prepared.display())))?;
                let mut write_failed = false;
                let mut limit_hit: Option<FreerarError> = None;
                let mut entry_bytes: u64 = 0;
                let r = xar_native::stream_entry(path, &arch, ze, None, &mut |d| {
                    if write_failed || limit_hit.is_some() {
                        return false;
                    }
                    if opts.limits.max_file_bytes > 0 && entry_bytes + d.len() as u64 > opts.limits.max_file_bytes {
                        limit_hit = Some(FreerarError::blocked(format!("Extraction blocked: {clean} exceeds the single-file size limit")));
                        return false;
                    }
                    if opts.limits.max_total_bytes > 0 && res.bytes + entry_bytes + d.len() as u64 > opts.limits.max_total_bytes {
                        limit_hit = Some(FreerarError::blocked("Extraction blocked: total extracted size limit reached"));
                        return false;
                    }
                    if file.write_all(d).is_err() {
                        write_failed = true;
                        return false;
                    }
                    entry_bytes += d.len() as u64;
                    bytes_done += d.len() as u64;
                    ctx.emit(Progress { entry_index: idx + 1, entry_count: total_entries, bytes_done, bytes_total: total_bytes.max(bytes_done), current: clean.clone() });
                    !ctx.cancelled()
                });
                drop(file);
                if let Some(err) = limit_hit {
                    let _ = fs::remove_file(&prepared);
                    return Err(err);
                }
                if write_failed {
                    let _ = fs::remove_file(&prepared);
                    return Err(FreerarError::general(format!("error writing: {}", prepared.display())));
                }
                if let Err(e) = r {
                    let _ = fs::remove_file(&prepared);
                    return Err(e);
                }
                if ctx.cancelled() {
                    let _ = fs::remove_file(&prepared);
                    return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
                }
                libarchive::apply_metadata(&prepared, if ze.mode == 0 { 0o644 } else { ze.mode }, ze.mtime, opts.preserve_permissions, opts.preserve_mtime);
                res.bytes += entry_bytes;
                res.entries += 1;
                idx += 1;
                ctx.emit(Progress { entry_index: idx, entry_count: total_entries, bytes_done, bytes_total: total_bytes.max(bytes_done), current: clean.clone() });
                if ctx.cancelled() {
                    return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
                }
            }
        }
    }
    for (p, mode, mtime) in dirs.iter().rev() {
        libarchive::apply_metadata(p, if *mode == 0 { 0o755 } else { *mode }, *mtime, opts.preserve_permissions, opts.preserve_mtime);
    }
    Ok(res)
}

fn test_xar_native(archive: &str, pre_total: u64, pre_count: u32, ctx: &OpContext) -> Result<ResultInfo> {
    let path = Path::new(archive);
    let arch = xar_native::read_archive(path)?;
    let mut res = ResultInfo { ok: true, cancelled: false, code: 0, error: String::new(), entries: 0, skipped: 0, bytes: 0 };
    let mut done: u64 = 0;
    let mut idx: u32 = 0;
    for ze in &arch.entries {
        idx += 1;
        if ze.kind == xar_native::EntryKind::File {
            let r = xar_native::stream_entry(path, &arch, ze, None, &mut |d| {
                done += d.len() as u64;
                res.bytes = done;
                ctx.emit(Progress { entry_index: idx, entry_count: pre_count, bytes_done: done, bytes_total: pre_total.max(done), current: ze.name.clone() });
                !ctx.cancelled()
            });
            match r {
                Ok((_, true)) => {}
                Ok((_, false)) => {
                    if ctx.cancelled() {
                        return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: 0, bytes: res.bytes });
                    }
                    return Err(FreerarError::corrupt(format!("{}: extraction stopped early", ze.name)));
                }
                Err(e) => return Err(e),
            }
        }
        res.entries += 1;
    }
    Ok(res)
}

// ---- native FR (.fr) extract / test ----------------------------------------

fn extract_fr_native(archive: &str, opts: &ExtractOptions, ctx: &OpContext) -> Result<ResultInfo> {
    let dest = if opts.destination.as_os_str().is_empty() { PathBuf::from(".") } else { opts.destination.clone() };
    fs::create_dir_all(&dest).map_err(|e| FreerarError::general(format!("cannot create destination: {e}")))?;
    let path = Path::new(archive);
    let arch = fr_native::read_archive(path)?;
    let total_bytes: u64 = arch.entries.iter().filter(|e| e.kind == fr_native::FrKind::File).map(|e| e.size).sum();
    let total_entries = arch.entries.len() as u32;
    let mut res = ResultInfo { ok: true, cancelled: false, code: 0, error: String::new(), entries: 0, skipped: 0, bytes: 0 };
    let mut dirs: Vec<(PathBuf, u32, i64)> = Vec::new();
    let mut bytes_done: u64 = 0;
    let mut idx: u32 = 0;

    for ze in &arch.entries {
        let Some(clean) = sanitize_entry_path(&ze.name) else {
            res.skipped += 1;
            continue;
        };
        if !matches_any(&opts.include_patterns, &clean) {
            continue;
        }
        if opts.limits.max_entries > 0 && res.entries as u64 >= opts.limits.max_entries {
            return Err(FreerarError::blocked(format!(
                "Extraction blocked: entry limit reached ({})",
                opts.limits.max_entries
            )));
        }
        let target = crate::security::clean_path_join(&dest, &clean);
        match ze.kind {
            fr_native::FrKind::Dir => {
                fs::create_dir_all(&target).map_err(|e| FreerarError::general(format!("cannot create directory {}: {e}", target.display())))?;
                dirs.push((target, ze.mode, ze.mtime));
                res.entries += 1;
                idx += 1;
                ctx.emit(Progress { entry_index: idx, entry_count: total_entries, bytes_done, bytes_total: total_bytes.max(bytes_done), current: clean.clone() });
                if ctx.cancelled() {
                    return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
                }
            }
            fr_native::FrKind::Symlink => {
                if opts.no_symlinks || !symlink_stays_inside(&clean, &ze.link) {
                    res.skipped += 1;
                    continue;
                }
                if let Some(parent) = target.parent() {
                    fs::create_dir_all(parent).ok();
                }
                let Some(prepared) = libarchive::prepare_target(&target, 0, opts.overwrite, ctx) else {
                    res.skipped += 1;
                    continue;
                };
                #[cfg(unix)]
                let ok = std::os::unix::fs::symlink(&ze.link, &prepared).is_ok();
                #[cfg(windows)]
                let ok = std::os::windows::fs::symlink_file(&ze.link, &prepared).is_ok();
                if !ok {
                    res.skipped += 1;
                    continue;
                }
                res.entries += 1;
                idx += 1;
                ctx.emit(Progress { entry_index: idx, entry_count: total_entries, bytes_done, bytes_total: total_bytes.max(bytes_done), current: clean.clone() });
                if ctx.cancelled() {
                    return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
                }
            }
            fr_native::FrKind::File => {
                if opts.limits.max_file_bytes > 0 && ze.size > opts.limits.max_file_bytes {
                    return Err(FreerarError::blocked(format!("Extraction blocked: {clean} exceeds the single-file size limit")));
                }
                if opts.limits.max_total_bytes > 0 && res.bytes + ze.size > opts.limits.max_total_bytes {
                    return Err(FreerarError::blocked("Extraction blocked: total extracted size limit reached"));
                }
                if let Some(parent) = target.parent() {
                    fs::create_dir_all(parent).map_err(|e| FreerarError::general(format!("cannot create directory for {clean}: {e}")))?;
                }
                let Some(prepared) = libarchive::prepare_target(&target, ze.size, opts.overwrite, ctx) else {
                    res.skipped += 1;
                    continue;
                };
                let mut file = fs::File::create(&prepared).map_err(|e| FreerarError::general(format!("cannot write: {}: {e}", prepared.display())))?;
                let mut write_failed = false;
                let mut limit_hit: Option<FreerarError> = None;
                let mut entry_bytes: u64 = 0;
                let r = fr_native::stream_entry(path, ze, None, &mut |d| {
                    if write_failed || limit_hit.is_some() {
                        return false;
                    }
                    if opts.limits.max_file_bytes > 0 && entry_bytes + d.len() as u64 > opts.limits.max_file_bytes {
                        limit_hit = Some(FreerarError::blocked(format!("Extraction blocked: {clean} exceeds the single-file size limit")));
                        return false;
                    }
                    if opts.limits.max_total_bytes > 0 && res.bytes + entry_bytes + d.len() as u64 > opts.limits.max_total_bytes {
                        limit_hit = Some(FreerarError::blocked("Extraction blocked: total extracted size limit reached"));
                        return false;
                    }
                    if file.write_all(d).is_err() {
                        write_failed = true;
                        return false;
                    }
                    entry_bytes += d.len() as u64;
                    bytes_done += d.len() as u64;
                    ctx.emit(Progress { entry_index: idx + 1, entry_count: total_entries, bytes_done, bytes_total: total_bytes.max(bytes_done), current: clean.clone() });
                    !ctx.cancelled()
                });
                drop(file);
                if let Some(err) = limit_hit {
                    let _ = fs::remove_file(&prepared);
                    return Err(err);
                }
                if write_failed {
                    let _ = fs::remove_file(&prepared);
                    return Err(FreerarError::general(format!("error writing: {}", prepared.display())));
                }
                if let Err(e) = r {
                    let _ = fs::remove_file(&prepared);
                    return Err(e);
                }
                if ctx.cancelled() {
                    let _ = fs::remove_file(&prepared);
                    return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
                }
                libarchive::apply_metadata(&prepared, if ze.mode == 0 { 0o644 } else { ze.mode }, ze.mtime, opts.preserve_permissions, opts.preserve_mtime);
                res.bytes += entry_bytes;
                res.entries += 1;
                idx += 1;
                ctx.emit(Progress { entry_index: idx, entry_count: total_entries, bytes_done, bytes_total: total_bytes.max(bytes_done), current: clean.clone() });
                if ctx.cancelled() {
                    return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: res.skipped, bytes: res.bytes });
                }
            }
        }
    }
    for (p, mode, mtime) in dirs.iter().rev() {
        libarchive::apply_metadata(p, if *mode == 0 { 0o755 } else { *mode }, *mtime, opts.preserve_permissions, opts.preserve_mtime);
    }
    Ok(res)
}

fn test_fr_native(archive: &str, pre_total: u64, pre_count: u32, ctx: &OpContext) -> Result<ResultInfo> {
    let path = Path::new(archive);
    let arch = fr_native::read_archive(path)?;
    let mut res = ResultInfo { ok: true, cancelled: false, code: 0, error: String::new(), entries: 0, skipped: 0, bytes: 0 };
    let mut done: u64 = 0;
    let mut idx: u32 = 0;
    for ze in &arch.entries {
        idx += 1;
        if ze.kind == fr_native::FrKind::File {
            let r = fr_native::stream_entry(path, ze, None, &mut |d| {
                done += d.len() as u64;
                res.bytes = done;
                ctx.emit(Progress { entry_index: idx, entry_count: pre_count, bytes_done: done, bytes_total: pre_total.max(done), current: ze.name.clone() });
                !ctx.cancelled()
            });
            match r {
                Ok((_, true)) => {}
                Ok((_, false)) => {
                    if ctx.cancelled() {
                        return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: 0, bytes: res.bytes });
                    }
                    return Err(FreerarError::corrupt(format!("{}: verification stopped early", ze.name)));
                }
                Err(e) => return Err(e),
            }
        }
        res.entries += 1;
    }
    Ok(res)
}

// ---- extract ---------------------------------------------------------------

pub fn extract(archive: &str, opts: &ExtractOptions, ctx: &OpContext) -> Result<ResultInfo> {
    if fr_native::looks_like_fr(Path::new(archive)) {
        return extract_fr_native(archive, opts, ctx);
    }
    if xar_native::looks_like_xar(Path::new(archive)) {
        return extract_xar_native(archive, opts, ctx);
    }
    let pre = list(archive, &OpContext::default());
    let has_encrypted = pre.entries.iter().any(|e| e.is_encrypted);
    if Path::new(archive).exists() && zip_native::looks_like_zip(Path::new(archive)) && has_encrypted {
        return extract_zip_native(archive, opts, ctx);
    }
    let (total, count) = if pre.ok { (pre.total_size, pre.entries.len() as u32) } else { (0, 0) };
    libarchive::extract(archive, opts, total, count, ctx)
}

// ---- test ------------------------------------------------------------------

pub fn test(archive: &str, password: Option<&str>, ctx: &OpContext) -> Result<ResultInfo> {
    let _ = password;
    let pre = list(archive, &OpContext::default());
    if fr_native::looks_like_fr(Path::new(archive)) {
        return test_fr_native(archive, pre.total_size, pre.entries.len() as u32, ctx);
    }
    if xar_native::looks_like_xar(Path::new(archive)) {
        return test_xar_native(archive, pre.total_size, pre.entries.len() as u32, ctx);
    }
    let has_encrypted = pre.entries.iter().any(|e| e.is_encrypted);
    if Path::new(archive).exists() && zip_native::looks_like_zip(Path::new(archive)) && has_encrypted {
        let path = Path::new(archive);
        let mut entries = Vec::new();
        match zip_native::read_directory(path, &mut entries) {
            Ok(ZipStatus::Ok) => {}
            Ok(st) => return Err(FreerarError::new(zip_code(st), st.message("cannot read ZIP directory"))),
            Err((st, msg)) => return Err(FreerarError::new(zip_code(st), msg)),
        }
        let pw = password.unwrap_or("");
        let total_entries = entries.len() as u32;
        let mut res = ResultInfo { ok: true, cancelled: false, code: 0, error: String::new(), entries: 0, skipped: 0, bytes: 0 };
        let mut idx: u32 = 0;
        let mut done: u64 = 0;
        for ze in &entries {
            idx += 1;
            if ze.is_dir() {
                res.entries += 1;
                continue;
            }
            let (st, err) = zip_native::extract_entry(path, ze, pw, &mut |d| {
                done += d.len() as u64;
                res.bytes = done;
                ctx.emit(Progress { entry_index: idx, entry_count: total_entries, bytes_done: done, bytes_total: pre.total_size.max(done), current: ze.name.clone() });
                !ctx.cancelled()
            });
            if st == ZipStatus::Cancelled {
                return Ok(ResultInfo { ok: false, cancelled: true, code: ErrorCode::General.as_i32(), error: "Cancelled".into(), entries: res.entries, skipped: 0, bytes: res.bytes });
            }
            if st != ZipStatus::Ok {
                return Err(FreerarError::new(zip_code(st), format!("{}: {}", ze.name, err)));
            }
            res.entries += 1;
        }
        return Ok(res);
    }
    let (total, count) = if pre.ok { (pre.total_size, pre.entries.len() as u32) } else { (0, 0) };
    libarchive::test(archive, total, count, ctx)
}

// ---- read_entry ------------------------------------------------------------

pub fn read_entry(
    archive: &str,
    entry_path: &str,
    max_bytes: u64,
    password: Option<&str>,
) -> ReadEntryResult {
    let mut out = ReadEntryResult::default();
    let want = entry_path.trim_end_matches('/');
    let path = Path::new(archive);
    if zip_native::looks_like_zip(path) {
        let mut entries = Vec::new();
        match zip_native::read_directory(path, &mut entries) {
            Ok(ZipStatus::Ok) => {
                if let Some(ze) = entries.iter().find(|z| {
                    z.name == entry_path || z.name.trim_end_matches('/') == want
                }) {
                    if ze.is_dir() {
                        out.error = "Entry is a folder".into();
                        out.code = ErrorCode::General.as_i32();
                        return out;
                    }
                    let mut data: Vec<u8> = Vec::new();
                    let mut full: u64 = 0;
                    let pw = password.unwrap_or("");
                    let (st, err) = zip_native::extract_entry(path, ze, pw, &mut |d| {
                        if (data.len() as u64) < max_bytes {
                            let take = (d.len() as u64).min(max_bytes - data.len() as u64) as usize;
                            data.extend_from_slice(&d[..take]);
                        }
                        full += d.len() as u64;
                        true
                    });
                    if st != ZipStatus::Ok {
                        out.code = zip_code(st).as_i32();
                        out.error = if err.is_empty() { "extraction failed".into() } else { err };
                        return out;
                    }
                    out.ok = true;
                    out.code = 0;
                    out.full_size = full;
                    out.truncated = full > max_bytes;
                    out.is_symlink = ze.is_symlink();
                    out.data = base64::engine::general_purpose::STANDARD.encode(&data);
                    return out;
                }
                // Not in this ZIP? fall through to libarchive error path.
            }
            Ok(ZipStatus::Unsupported) | Ok(ZipStatus::IoError) => {}
            Ok(st) => {
                out.code = zip_code(st).as_i32();
                out.error = "cannot read ZIP directory".into();
                return out;
            }
            Err((st, msg)) => {
                out.code = zip_code(st).as_i32();
                out.error = msg;
                return out;
            }
        }
    }
    if fr_native::looks_like_fr(path) {
        match fr_native::read_archive(path) {
            Ok(arch) => {
                if let Some(ze) = arch.entries.iter().find(|z| z.name == entry_path || z.name.trim_end_matches('/') == want) {
                    if ze.kind == fr_native::FrKind::Dir {
                        out.error = "Entry is a folder".into();
                        out.code = ErrorCode::General.as_i32();
                        return out;
                    }
                    if ze.kind == fr_native::FrKind::Symlink {
                        out.ok = true;
                        out.code = 0;
                        out.full_size = 0;
                        out.truncated = false;
                        out.is_symlink = true;
                        return out;
                    }
                    let mut data: Vec<u8> = Vec::new();
                    let mut full: u64 = 0;
                    let r = fr_native::stream_entry(path, ze, Some(max_bytes), &mut |d| {
                        if (data.len() as u64) < max_bytes {
                            let take = (d.len() as u64).min(max_bytes - data.len() as u64) as usize;
                            data.extend_from_slice(&d[..take]);
                        }
                        full += d.len() as u64;
                        true
                    });
                    match r {
                        Ok(_) => {
                            out.ok = true;
                            out.code = 0;
                            out.full_size = ze.size;
                            out.truncated = ze.size > max_bytes;
                            out.is_symlink = false;
                            out.data = base64::engine::general_purpose::STANDARD.encode(&data);
                            return out;
                        }
                        Err(e) => {
                            out.code = e.code.as_i32();
                            out.error = e.message;
                            return out;
                        }
                    }
                }
                out.code = ErrorCode::General.as_i32();
                out.error = format!("Entry not found: {entry_path}");
                return out;
            }
            Err(e) => {
                out.code = e.code.as_i32();
                out.error = e.message;
                return out;
            }
        }
    }
    if xar_native::looks_like_xar(path) {
        match xar_native::read_archive(path) {
            Ok(arch) => {
                if let Some(ze) = arch.entries.iter().find(|z| z.name == entry_path || z.name.trim_end_matches('/') == want) {
                    if ze.kind == xar_native::EntryKind::Dir {
                        out.error = "Entry is a folder".into();
                        out.code = ErrorCode::General.as_i32();
                        return out;
                    }
                    if ze.kind == xar_native::EntryKind::Symlink {
                        out.ok = true;
                        out.code = 0;
                        out.full_size = 0;
                        out.truncated = false;
                        out.is_symlink = true;
                        return out;
                    }
                    let mut data: Vec<u8> = Vec::new();
                    let mut full: u64 = 0;
                    let r = xar_native::stream_entry(path, &arch, ze, Some(max_bytes), &mut |d| {
                        if (data.len() as u64) < max_bytes {
                            let take = (d.len() as u64).min(max_bytes - data.len() as u64) as usize;
                            data.extend_from_slice(&d[..take]);
                        }
                        full += d.len() as u64;
                        true
                    });
                    match r {
                        Ok(_) => {
                            out.ok = true;
                            out.code = 0;
                            out.full_size = ze.size;
                            out.truncated = ze.size > max_bytes;
                            out.is_symlink = false;
                            out.data = base64::engine::general_purpose::STANDARD.encode(&data);
                            return out;
                        }
                        Err(e) => {
                            out.code = e.code.as_i32();
                            out.error = e.message;
                            return out;
                        }
                    }
                }
                out.code = ErrorCode::General.as_i32();
                out.error = format!("Entry not found: {entry_path}");
                return out;
            }
            Err(e) => {
                out.code = e.code.as_i32();
                out.error = e.message;
                return out;
            }
        }
    }
    let ctx = OpContext::default();
    match libarchive::read_entry(archive, entry_path, max_bytes, &ctx) {
        Ok((data, full, truncated, is_symlink)) => {
            out.ok = true;
            out.code = 0;
            out.full_size = full;
            out.truncated = truncated;
            out.is_symlink = is_symlink;
            out.data = base64::engine::general_purpose::STANDARD.encode(&data);
        }
        Err(e) => {
            out.code = e.code.as_i32();
            out.error = e.message;
        }
    }
    out
}

struct TempDir(PathBuf);
impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn make_temp_dir(prefix: &str) -> Result<TempDir> {
    let base = std::env::temp_dir();
    let ticks = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_nanos()).unwrap_or(0);
    for attempt in 0..100u32 {
        let dir = base.join(format!("{prefix}{ticks}-{attempt}"));
        match fs::create_dir(&dir) {
            Ok(()) => return Ok(TempDir(dir)),
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(FreerarError::general(format!("cannot create temporary directory: {e}"))),
        }
    }
    Err(FreerarError::general("cannot create temporary directory"))
}

pub fn extract_entry_to(
    archive: &str,
    entry_path: &str,
    dest_file: &str,
    password: Option<&str>,
    ctx: &OpContext,
) -> Result<ResultInfo> {
    if dest_file.is_empty() {
        return Err(FreerarError::general("no destination file"));
    }
    let target = PathBuf::from(dest_file);
    if let Some(parent) = target.parent() {
        if !parent.as_os_str().is_empty() {
            fs::create_dir_all(parent).map_err(|e| FreerarError::general(format!("cannot create destination folder: {e}")))?;
        }
    }
    let tmp = make_temp_dir("freerar-one-")?;
    let mut opts = ExtractOptions {
        destination: tmp.0.clone(),
        overwrite: OverwritePolicy::Overwrite,
        include_patterns: vec![format!("={entry_path}")],
        preserve_permissions: true,
        preserve_mtime: true,
        no_symlinks: false,
        password: password.map(|p| crate::secret::SecretString::from(p)),
        limits: Default::default(),
    };
    let _ = &mut opts;
    let r = extract(archive, &opts, ctx)?;
    let _ = r;
    let mut src: Option<PathBuf> = None;
    collect_first_file(&tmp.0, &mut src);
    let Some(src) = src else {
        return Err(FreerarError::general(format!("Entry not found or empty: {entry_path}")));
    };
    if fs::symlink_metadata(&target).is_ok() {
        let _ = fs::remove_dir_all(&target).or_else(|_| fs::remove_file(&target));
    }
    if fs::rename(&src, &target).is_err() {
        fs::copy(&src, &target).map_err(|e| FreerarError::general(format!("cannot write {dest_file}: {e}")))?;
    }
    Ok(ResultInfo::ok(1, 0, 0))
}

fn collect_first_file(dir: &Path, out: &mut Option<PathBuf>) {
    if out.is_some() {
        return;
    }
    let Ok(rd) = fs::read_dir(dir) else { return };
    for ent in rd.flatten() {
        if out.is_some() {
            return;
        }
        let p = ent.path();
        let Ok(st) = fs::symlink_metadata(&p) else { continue };
        if st.is_dir() && !st.file_type().is_symlink() {
            collect_first_file(&p, out);
        } else {
            *out = Some(p);
        }
    }
}

// ---- create ----------------------------------------------------------------

pub fn create(archive: &str, inputs: &[String], opts: &CreateOptions, ctx: &OpContext) -> Result<ResultInfo> {
    if inputs.is_empty() {
        return Err(FreerarError::general("no input files"));
    }
    if archive.is_empty() {
        return Err(FreerarError::general("no output archive path"));
    }
    let mut items: Vec<CreateItem> = Vec::new();
    let mut errors: Vec<String> = Vec::new();
    let mut seen: Vec<String> = Vec::new();
    for raw in inputs {
        let p = PathBuf::from(raw);
        let Some(file_name) = p.file_name().and_then(|s| s.to_str()) else {
            errors.push(format!("invalid input path: {raw}"));
            continue;
        };
        let mut base = file_name.to_owned();
        if seen.contains(&base) {
            base = unique_member_name(&base, &seen);
        }
        seen.push(base.clone());
        let before = items.len();
        collect_item(&p, &base, opts, &mut items, &mut errors);
        if items.len() == before && errors.is_empty() {
            errors.push(format!("nothing to archive: {raw}"));
        }
    }
    if items.is_empty() {
        return Err(FreerarError::general(errors.first().cloned().unwrap_or_else(|| "no input files".into())));
    }

    if opts.format.is_single_file() {
        let single_ok = inputs.len() == 1 && items.len() == 1 && matches!(items[0].source, CreateSource::File(_));
        if !single_ok {
            return Err(FreerarError::general(format!(
                "{} is a single-file compression format; give exactly one regular file (use tar.gz / tar.xz / tar.zst / tar.lz4 for archives)",
                opts.format.as_str()
            )));
        }
    }

    if opts.format == FormatId::Jar {
        let has_manifest = items.iter().any(|i| i.name.eq_ignore_ascii_case("META-INF/MANIFEST.MF"));
        if !has_manifest {
            let manifest = format!(
                "Manifest-Version: 1.0\r\nCreated-By: FreeRAR {}\r\n\r\n",
                env!("CARGO_PKG_VERSION")
            )
            .into_bytes();
            items.insert(
                0,
                CreateItem { name: "META-INF/".into(), source: CreateSource::Dir, mode: 0o755, mtime: now_secs(), size: 0 },
            );
            items.insert(
                0,
                CreateItem { name: "META-INF/MANIFEST.MF".into(), source: CreateSource::Synthetic(manifest), mode: 0o644, mtime: now_secs(), size: 0 },
            );
        }
    }

    let has_password = opts.password.as_ref().map(|p| !p.is_empty()).unwrap_or(false);
    if has_password {
        if !opts.format.can_encrypt() {
            return Err(FreerarError::unsupported(
                "encryption is only supported for ZIP and JAR archives (AES-256 or ZipCrypto)",
            ));
        }
        let ticks = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_nanos()).unwrap_or(0);
        let tmp_path = format!("{archive}.part-{ticks}");
        let mut zi: Vec<zip_native::CreateItem> = Vec::with_capacity(items.len());
        for it in &items {
            let (source, size) = match &it.source {
                CreateSource::File(p) => (zip_native::ItemSource::File(p.to_string_lossy().into_owned()), it.size),
                CreateSource::Dir => (zip_native::ItemSource::Dir, 0),
                CreateSource::Symlink(target) => (zip_native::ItemSource::Symlink(target.clone()), 0),
                CreateSource::Synthetic(d) => (zip_native::ItemSource::Synthetic(String::from_utf8_lossy(d).into_owned()), d.len() as u64),
            };
            zi.push(zip_native::CreateItem { name: it.name.clone(), source, mode: it.mode, mtime: it.mtime, size });
        }
        let crypto = match opts.crypto {
            crate::options::WriteCrypto::ZipCrypto => zip_native::CryptoMode::ZipCrypto,
            _ => zip_native::CryptoMode::Aes256,
        };
        let zp = zip_native::CreateParams {
            crypto,
            password: opts.password.as_ref().map(|s| s.as_str().to_owned()).unwrap_or_default(),
            level: opts.level,
            tmp_path: tmp_path.clone(),
        };
        let mut idx: u32 = 0;
        let mut last_name = String::new();
        let (st, err) = zip_native::create_zip(&zp, &zi, &mut |done, total, name| {
            if name != last_name {
                last_name = name.to_owned();
                idx += 1;
            }
            ctx.emit(Progress { entry_index: idx, entry_count: zi.len() as u32, bytes_done: done, bytes_total: total.max(done), current: name.to_owned() });
            !ctx.cancelled()
        });
        if st != ZipStatus::Ok {
            let _ = fs::remove_file(&tmp_path);
            if st == ZipStatus::Cancelled {
                return Err(FreerarError::general("Cancelled"));
            }
            return Err(FreerarError::new(zip_code(st), err));
        }
        let out_path = PathBuf::from(archive);
        if fs::rename(&tmp_path, &out_path).is_err() {
            #[cfg(windows)]
            {
                let _ = fs::remove_file(&out_path);
            }
            if fs::rename(&tmp_path, &out_path).is_err() {
                let _ = fs::remove_file(&tmp_path);
                return Err(FreerarError::general("cannot move archive into place"));
            }
        }
        return Ok(ResultInfo::ok(zi.len() as i32, 0, zi.iter().map(|i| i.size).sum()));
    }

    if opts.format == FormatId::Xar {
        return xar_native::create_xar(archive, &items, opts, ctx);
    }
    if opts.format == FormatId::Fr {
        return fr_native::create_fr(archive, &items, opts, ctx);
    }

    libarchive::create(archive, &items, opts, ctx)
}

fn unique_member_name(name: &str, seen: &[String]) -> String {
    if !seen.iter().any(|s| s == name) {
        return name.to_owned();
    }
    let (dir, base) = match name.rfind('/') {
        Some(i) => (&name[..=i], &name[i + 1..]),
        None => ("", name),
    };
    let (stem, ext) = match base.rfind('.') {
        Some(i) if i > 0 => (&base[..i], &base[i..]),
        _ => (base, ""),
    };
    for n in 1..100_000 {
        let cand = format!("{dir}{stem} ({n}){ext}");
        if !seen.iter().any(|s| s == &cand) {
            return cand;
        }
    }
    name.to_owned()
}

fn collect_item(p: &Path, name: &str, opts: &CreateOptions, items: &mut Vec<CreateItem>, errors: &mut Vec<String>) {
    if !opts.excludes.is_empty() && matches_any(&opts.excludes, name) {
        return;
    }
    let Ok(sm) = fs::symlink_metadata(p) else {
        errors.push(format!("cannot stat: {}", p.display()));
        return;
    };
    if sm.file_type().is_symlink() && !opts.follow_symlinks {
        let target = fs::read_link(p).map(|t| t.to_string_lossy().into_owned()).unwrap_or_default();
        items.push(CreateItem { name: name.to_owned(), source: CreateSource::Symlink(target), mode: 0o777, mtime: now_secs(), size: 0 });
        return;
    }
    let meta = if opts.follow_symlinks { fs::metadata(p) } else { fs::symlink_metadata(p) };
    let Ok(meta) = meta else {
        errors.push(format!("cannot stat: {}", p.display()));
        return;
    };
    if meta.is_dir() {
        items.push(CreateItem { name: name.to_owned(), source: CreateSource::Dir, mode: file_mode(p).max(0o700), mtime: path_mtime(p), size: 0 });
        let Ok(rd) = fs::read_dir(p) else {
            errors.push(format!("cannot read directory: {}", p.display()));
            return;
        };
        let mut kids: Vec<PathBuf> = rd.flatten().map(|e| e.path()).collect();
        kids.sort();
        for k in kids {
            if let Some(fname) = k.file_name().and_then(|s| s.to_str()) {
                collect_item(&k, &format!("{name}/{fname}"), opts, items, errors);
            }
        }
    } else if meta.is_file() {
        items.push(CreateItem {
            name: name.to_owned(),
            source: CreateSource::File(p.to_path_buf()),
            mode: file_mode(p),
            mtime: path_mtime(p),
            size: meta.len(),
        });
    }
}

// ---- convert ---------------------------------------------------------------

pub fn convert(
    source: &str,
    destination: &str,
    create_opts: &CreateOptions,
    source_opts: &ExtractOptions,
    ctx: &OpContext,
) -> Result<ResultInfo> {
    let tmp = make_temp_dir("freerar-convert-")?;
    let mut eo = source_opts.clone();
    eo.destination = tmp.0.clone();
    eo.overwrite = OverwritePolicy::Overwrite;
    eo.include_patterns.clear();
    eo.limits = Default::default();
    let _ = extract(source, &eo, ctx)?;
    let mut inputs: Vec<String> = Vec::new();
    if let Ok(rd) = fs::read_dir(&tmp.0) {
        let mut paths: Vec<PathBuf> = rd.flatten().map(|e| e.path()).collect();
        paths.sort();
        for p in paths {
            inputs.push(p.to_string_lossy().into_owned());
        }
    }
    if inputs.is_empty() {
        return Err(FreerarError::general("archive is empty: nothing to convert"));
    }
    create(destination, &inputs, create_opts, ctx)
}

/// Streaming SHA-256 of a file (used by the CLI hash command).
pub fn sha256_file(path: &str) -> Result<String> {
    let mut f = fs::File::open(path).map_err(|e| FreerarError::general(format!("cannot open {path}: {e}")))?;
    let mut h = Sha256::new();
    let mut buf = vec![0u8; 64 * 1024];
    use std::io::Read;
    loop {
        let n = f.read(&mut buf).map_err(|e| FreerarError::general(format!("read error: {e}")))?;
        if n == 0 {
            break;
        }
        h.update(&buf[..n]);
    }
    Ok(format!("{:x}", h.finalize()))
}

/// Unique path helper re-exported for FFI/CLI callers.
pub fn unique_name(p: &Path) -> PathBuf {
    unique_name_utf8(p)
}


// ---- rewrite-based archive editing (add / delete) --------------------------

fn detect_output_crypto(archive: &str, password: Option<&str>) -> Result<(Option<SecretString>, WriteCrypto)> {
    let path = Path::new(archive);
    if zip_native::looks_like_zip(path) {
        let mut entries = Vec::new();
        if let Ok(zip_native::Status::Ok) = zip_native::read_directory(path, &mut entries) {
            if let Some(e) = entries.iter().find(|e| e.encrypted) {
                let pw = match password {
                    Some(p) if !p.is_empty() => p,
                    _ => {
                        return Err(FreerarError::bad_password(
                            "Password required to update this encrypted archive",
                        ))
                    }
                };
                let crypto = if e.aes { WriteCrypto::Aes256 } else { WriteCrypto::ZipCrypto };
                return Ok((Some(SecretString::from(pw)), crypto));
            }
        }
    }
    Ok((None, WriteCrypto::None))
}

fn remove_path_any(p: &Path) {
    let _ = fs::remove_dir_all(p).or_else(|_| fs::remove_file(p));
}

fn copy_recursive(src: &Path, dst: &Path) -> Result<()> {
    let meta = fs::symlink_metadata(src)
        .map_err(|e| FreerarError::general(format!("cannot stat {}: {e}", src.display())))?;
    let ft = meta.file_type();
    if ft.is_symlink() {
        let target = fs::read_link(src)
            .map_err(|e| FreerarError::general(format!("cannot read symlink {}: {e}", src.display())))?;
        if let Some(parent) = dst.parent() {
            fs::create_dir_all(parent).map_err(|e| FreerarError::general(format!("cannot create {}: {e}", parent.display())))?;
        }
        if fs::symlink_metadata(dst).is_ok() {
            remove_path_any(dst);
        }
        #[cfg(unix)]
        std::os::unix::fs::symlink(&target, dst)
            .map_err(|e| FreerarError::general(format!("cannot create symlink {}: {e}", dst.display())))?;
        #[cfg(windows)]
        std::os::windows::fs::symlink_file(&target, dst)
            .map_err(|e| FreerarError::general(format!("cannot create symlink {}: {e}", dst.display())))?;
    } else if ft.is_dir() {
        fs::create_dir_all(dst)
            .map_err(|e| FreerarError::general(format!("cannot create {}: {e}", dst.display())))?;
        let rd = fs::read_dir(src)
            .map_err(|e| FreerarError::general(format!("cannot read {}: {e}", src.display())))?;
        for ent in rd.flatten() {
            copy_recursive(&ent.path(), &dst.join(ent.file_name()))?;
        }
    } else if ft.is_file() {
        if let Some(parent) = dst.parent() {
            fs::create_dir_all(parent).map_err(|e| FreerarError::general(format!("cannot create {}: {e}", parent.display())))?;
        }
        if fs::symlink_metadata(dst).is_ok() {
            remove_path_any(dst);
        }
        fs::copy(src, dst).map_err(|e| FreerarError::general(format!("cannot copy {}: {e}", src.display())))?;
    }
    Ok(())
}

fn sorted_children_strings(dir: &Path) -> Result<Vec<String>> {
    let mut kids: Vec<PathBuf> = fs::read_dir(dir)
        .map_err(|e| FreerarError::general(format!("cannot read {}: {e}", dir.display())))?
        .flatten()
        .map(|e| e.path())
        .collect();
    kids.sort();
    Ok(kids.iter().map(|p| p.to_string_lossy().into_owned()).collect())
}

fn prepare_repack(archive: &str, password: Option<&str>, ctx: &OpContext) -> Result<(TempDir, FormatId, Option<SecretString>, WriteCrypto)> {
    let path = Path::new(archive);
    if !path.is_file() {
        return Err(FreerarError::general(format!("archive not found: {archive}")));
    }
    let format = FormatId::from_extension(archive).ok_or_else(|| {
        FreerarError::unsupported(format!("cannot update '{archive}': unknown archive format extension"))
    })?;
    if format.is_single_file() {
        return Err(FreerarError::unsupported(
            "cannot update single-file compressed archives (decompress, edit, recompress instead)",
        ));
    }
    let (out_pw, crypto) = detect_output_crypto(archive, password)?;
    let tmp = make_temp_dir("freerar-repack-")?;
    let eo = ExtractOptions {
        destination: tmp.0.clone(),
        overwrite: OverwritePolicy::Overwrite,
        password: password.filter(|p| !p.is_empty()).map(SecretString::from),
        ..Default::default()
    };
    let _ = extract(archive, &eo, ctx)?;
    Ok((tmp, format, out_pw, crypto))
}

fn finish_repack(archive: &str, tmp: &Path, format: FormatId, password: Option<SecretString>, crypto: WriteCrypto, ctx: &OpContext) -> Result<ResultInfo> {
    let inputs = sorted_children_strings(tmp)?;
    if inputs.is_empty() {
        return Err(FreerarError::general(
            "this operation would leave the archive empty; delete the archive file instead",
        ));
    }
    let copts = CreateOptions {
        format,
        level: 5,
        follow_symlinks: false,
        excludes: Vec::new(),
        password,
        crypto,
    };
    create(archive, &inputs, &copts, ctx)
}

/// Adds files/folders to an existing archive by extracting to a temporary
/// directory, merging the new inputs and rebuilding the archive atomically.
/// Encrypted ZIP/JAR archives stay encrypted with the same password.
pub fn add_to_archive(
    archive: &str,
    inputs: &[String],
    password: Option<&str>,
    ctx: &OpContext,
) -> Result<ResultInfo> {
    if inputs.is_empty() {
        return Err(FreerarError::general("no input files"));
    }
    let (tmp, format, out_pw, crypto) = prepare_repack(archive, password, ctx)?;
    for raw in inputs {
        let p = Path::new(raw);
        if !p.exists() && fs::symlink_metadata(p).is_err() {
            return Err(FreerarError::general(format!("not found: {raw}")));
        }
        let Some(name) = p.file_name() else {
            return Err(FreerarError::general(format!("invalid input path: {raw}")));
        };
        copy_recursive(p, &tmp.0.join(name))?;
    }
    finish_repack(archive, &tmp.0, format, out_pw, crypto, ctx)
}

fn prune_matches(dir: &Path, base: &Path, patterns: &[String], removed: &mut i32) -> Result<()> {
    let rd = fs::read_dir(dir)
        .map_err(|e| FreerarError::general(format!("cannot read {}: {e}", dir.display())))?;
    for ent in rd.flatten() {
        let p = ent.path();
        let rel = p
            .strip_prefix(base)
            .map(|r| r.to_string_lossy().replace('\\', "/"))
            .unwrap_or_default();
        if !rel.is_empty() && matches_any(patterns, &rel) {
            remove_path_any(&p);
            *removed += 1;
            continue;
        }
        let is_link = fs::symlink_metadata(&p).map(|m| m.file_type().is_symlink()).unwrap_or(false);
        if p.is_dir() && !is_link {
            prune_matches(&p, base, patterns, removed)?;
        }
    }
    Ok(())
}

/// Deletes entries matching patterns from an existing archive and rebuilds it.
/// Patterns follow the usual glob syntax; `=literal` selects a literal path
/// (and its children for folders).
pub fn delete_from_archive(
    archive: &str,
    patterns: &[String],
    password: Option<&str>,
    ctx: &OpContext,
) -> Result<ResultInfo> {
    if patterns.is_empty() {
        return Err(FreerarError::general("no entries specified to delete"));
    }
    let (tmp, format, out_pw, crypto) = prepare_repack(archive, password, ctx)?;
    let mut removed = 0i32;
    prune_matches(&tmp.0, &tmp.0, patterns, &mut removed)?;
    if removed == 0 {
        return Err(FreerarError::general("no matching entries found to delete"));
    }
    let mut r = finish_repack(archive, &tmp.0, format, out_pw, crypto, ctx)?;
    r.skipped = removed;
    Ok(r)
}
