// FreeRAR FFI — C ABI consumed by the Qt/QML desktop shell
// SPDX-License-Identifier: GPL-3.0-or-later
//
// JSON-in / JSON-out keeps the ABI forward compatible. All entry points catch
// panics; no unwinding crosses this boundary. See gui/include/freerar_ffi.h.

use std::cell::RefCell;
use std::ffi::{c_char, c_void, CStr, CString};
use std::path::PathBuf;
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;

use freerar_core::options::{
    CreateOptions, ExtractOptions, Limits, OverwritePolicy, WriteCrypto,
};
use freerar_core::progress::{CancelToken, OpContext, Progress};
use freerar_core::secret::SecretString;
use freerar_core::{ops, FormatId};
use serde::Deserialize;

#[repr(C)]
pub struct FrEngine {
    _private: u8,
}

#[repr(C)]
pub struct FrTask {
    cancel: CancelToken,
    join: Mutex<Option<JoinHandle<()>>>,
}

#[repr(C)]
pub struct FrProgress {
    pub bytes_done: u64,
    pub bytes_total: u64,
    pub entry_index: u32,
    pub entry_count: u32,
    pub current_utf8: *const c_char,
}

pub type FrAskOverwriteCb = extern "C" fn(user: *mut c_void, path_utf8: *const c_char, size: u64) -> i32;
pub type FrProgressCb = extern "C" fn(user: *mut c_void, p: *const FrProgress);
pub type FrDoneCb = extern "C" fn(user: *mut c_void, code: i32, result_json: *const c_char, error: *const c_char);

#[derive(Clone, Copy)]
struct UserPtr(*mut c_void);
unsafe impl Send for UserPtr {}
unsafe impl Sync for UserPtr {}

thread_local! {
    static LAST_ERROR: RefCell<CString> = RefCell::new(CString::new("").unwrap());
    static CAP_JSON: RefCell<CString> = RefCell::new(CString::new("").unwrap());
}

#[allow(dead_code)]
fn set_last_error(msg: &str) {
    let cleaned: String = msg.chars().filter(|c| *c != '\0').collect();
    LAST_ERROR.with(|e| *e.borrow_mut() = CString::new(cleaned).unwrap_or_else(|_| CString::new("").unwrap()));
}

fn to_cstring(s: &str) -> CString {
    CString::new(s.chars().filter(|c| *c != '\0').collect::<String>()).unwrap_or_else(|_| CString::new("").unwrap())
}

#[derive(Debug, Deserialize, Default)]
struct Request {
    #[serde(default)]
    op: String,
    #[serde(default)]
    archive: String,
    #[serde(default)]
    destination: String,
    #[serde(default)]
    inputs: Vec<String>,
    #[serde(default)]
    format: Option<String>,
    #[serde(default)]
    level: Option<i32>,
    #[serde(default)]
    crypto: Option<String>,
    #[serde(default)]
    password: Option<String>,
    #[serde(default)]
    new_password: Option<String>,
    #[serde(default)]
    overwrite: Option<String>,
    #[serde(default)]
    include: Vec<String>,
    #[serde(default)]
    exclude: Vec<String>,
    #[serde(default)]
    patterns: Vec<String>,
    #[serde(default)]
    follow_symlinks: Option<bool>,
    #[serde(default)]
    no_symlinks: Option<bool>,
    #[serde(default)]
    preserve_permissions: Option<bool>,
    #[serde(default)]
    preserve_times: Option<bool>,
    #[serde(default)]
    entry: Option<String>,
    #[serde(default)]
    dest_file: Option<String>,
    #[serde(default)]
    max_bytes: Option<u64>,
    #[serde(default)]
    max_entries: Option<u64>,
    #[serde(default)]
    max_total_bytes: Option<u64>,
    #[serde(default)]
    max_file_bytes: Option<u64>,
}

impl Request {
    fn overwrite_policy(&self) -> OverwritePolicy {
        match self.overwrite.as_deref().unwrap_or("ask") {
            "overwrite" | "yes" => OverwritePolicy::Overwrite,
            "skip" | "no" => OverwritePolicy::Skip,
            "rename" => OverwritePolicy::Rename,
            _ => OverwritePolicy::Ask,
        }
    }
}

fn make_progress_closure(prog: Option<FrProgressCb>, user: UserPtr) -> Box<dyn Fn(&Progress) + Send + Sync> {
    Box::new(move |p: &Progress| {
        let u = user;
        if let Some(cb) = prog {
            let c = to_cstring(&p.current);
            let fp = FrProgress {
                bytes_done: p.bytes_done,
                bytes_total: p.bytes_total,
                entry_index: p.entry_index,
                entry_count: p.entry_count,
                current_utf8: c.as_ptr(),
            };
            cb(u.0, &fp);
        }
    })
}

fn execute(req: Request, cancel: CancelToken, ask: Option<FrAskOverwriteCb>, prog: Option<FrProgressCb>, user: UserPtr) -> Result<String, (i32, String)> {
    let mut ctx = OpContext {
        cancel,
        progress: Some(make_progress_closure(prog, user)),
        ask_overwrite: None,
    };
    if let Some(ask_cb) = ask {
        let u = user;
        ctx.ask_overwrite = Some(Box::new(move |path: &str, size: u64| {
            let u = u;
            let c = to_cstring(path);
            match ask_cb(u.0, c.as_ptr(), size) {
                0 => OverwritePolicy::Overwrite,
                2 => OverwritePolicy::Rename,
                _ => OverwritePolicy::Skip,
            }
        }));
    }
    let fail = |e: freerar_core::FreerarError| -> (i32, String) { (e.code.as_i32(), e.message) };
    let parse_format = |fallback: &str| -> Result<FormatId, (i32, String)> {
        match &req.format {
            Some(f) => FormatId::parse(f).ok_or((3, format!("unknown format '{f}'"))),
            None => Ok(FormatId::from_extension(fallback).unwrap_or(FormatId::SevenZip)),
        }
    };
    match req.op.as_str() {
        "list" => {
            let r = ops::list(&req.archive, &ctx);
            Ok(serde_json::to_string(&r).unwrap_or_else(|_| "{}".into()))
        }
        "extract" => {
            let mut limits = Limits::default();
            limits.max_entries = req.max_entries.unwrap_or(0);
            limits.max_total_bytes = req.max_total_bytes.unwrap_or(0);
            limits.max_file_bytes = req.max_file_bytes.unwrap_or(0);
            let opts = ExtractOptions {
                destination: if req.destination.is_empty() { PathBuf::from(".") } else { PathBuf::from(&req.destination) },
                overwrite: req.overwrite_policy(),
                include_patterns: req.include.clone(),
                preserve_permissions: req.preserve_permissions.unwrap_or(true),
                preserve_mtime: req.preserve_times.unwrap_or(true),
                no_symlinks: req.no_symlinks.unwrap_or(false),
                password: req.password.clone().filter(|p| !p.is_empty()).map(SecretString::from),
                limits,
            };
            match ops::extract(&req.archive, &opts, &ctx) {
                Ok(info) => Ok(serde_json::to_string(&info).unwrap_or_else(|_| "{}".into())),
                Err(e) => Err(fail(e)),
            }
        }
        "create" => {
            let format = parse_format(&req.archive).map_err(|(c, m)| (c, m))?;
            let opts = CreateOptions {
                format,
                level: req.level.unwrap_or(5).clamp(0, 9),
                follow_symlinks: req.follow_symlinks.unwrap_or(false),
                excludes: req.exclude.clone(),
                password: req.password.clone().filter(|p| !p.is_empty()).map(SecretString::from),
                crypto: match req.crypto.as_deref() {
                    Some("zipcrypto") => WriteCrypto::ZipCrypto,
                    Some("aes256") => WriteCrypto::Aes256,
                    _ => WriteCrypto::None,
                },
            };
            match ops::create(&req.archive, &req.inputs, &opts, &ctx) {
                Ok(info) => Ok(serde_json::to_string(&info).unwrap_or_else(|_| "{}".into())),
                Err(e) => Err(fail(e)),
            }
        }
        "test" => match ops::test(&req.archive, req.password.as_deref(), &ctx) {
            Ok(info) => Ok(serde_json::to_string(&info).unwrap_or_else(|_| "{}".into())),
            Err(e) => Err(fail(e)),
        },
        "read_entry" => {
            let r = ops::read_entry(
                &req.archive,
                req.entry.as_deref().unwrap_or(""),
                req.max_bytes.unwrap_or(64 * 1024 * 1024),
                req.password.as_deref(),
            );
            Ok(serde_json::to_string(&r).unwrap_or_else(|_| "{}".into()))
        }
        "extract_entry_to" => {
            let r = ops::extract_entry_to(
                &req.archive,
                req.entry.as_deref().unwrap_or(""),
                req.dest_file.as_deref().unwrap_or(""),
                req.password.as_deref(),
                &ctx,
            );
            match r {
                Ok(info) => Ok(serde_json::to_string(&info).unwrap_or_else(|_| "{}".into())),
                Err(e) => Err(fail(e)),
            }
        }
        "add" => match ops::add_to_archive(&req.archive, &req.inputs, req.password.as_deref(), &ctx) {
            Ok(info) => Ok(serde_json::to_string(&info).unwrap_or_else(|_| "{}".into())),
            Err(e) => Err(fail(e)),
        },
        "delete" => match ops::delete_from_archive(&req.archive, &req.patterns, req.password.as_deref(), &ctx) {
            Ok(info) => Ok(serde_json::to_string(&info).unwrap_or_else(|_| "{}".into())),
            Err(e) => Err(fail(e)),
        },
        "hash" => match ops::sha256_file(&req.archive) {
            Ok(h) => Ok(serde_json::json!({"ok": true, "sha256": h}).to_string()),
            Err(e) => Err(fail(e)),
        },
        "convert" => {
            let format = parse_format(&req.destination).map_err(|(c, m)| (c, m))?;
            let create_opts = CreateOptions {
                format,
                level: req.level.unwrap_or(5).clamp(0, 9),
                follow_symlinks: false,
                excludes: req.exclude.clone(),
                password: req.new_password.clone().filter(|p| !p.is_empty()).map(SecretString::from),
                crypto: match req.crypto.as_deref() {
                    Some("zipcrypto") => WriteCrypto::ZipCrypto,
                    _ => WriteCrypto::Aes256,
                },
            };
            let extract_opts = ExtractOptions {
                password: req.password.clone().filter(|p| !p.is_empty()).map(SecretString::from),
                ..Default::default()
            };
            match ops::convert(&req.archive, &req.destination, &create_opts, &extract_opts, &ctx) {
                Ok(info) => Ok(serde_json::to_string(&info).unwrap_or_else(|_| "{}".into())),
                Err(e) => Err(fail(e)),
            }
        }
        other => Err((2, format!("unknown operation '{other}'"))),
    }
}

#[no_mangle]
pub extern "C" fn fr_version() -> *const c_char {
    static VERSION: std::sync::OnceLock<CString> = std::sync::OnceLock::new();
    let s = VERSION.get_or_init(|| to_cstring(freerar_core::VERSION));
    s.as_ptr()
}

#[no_mangle]
pub extern "C" fn fr_formats_json() -> *const c_char {
    static FORMATS: std::sync::OnceLock<CString> = std::sync::OnceLock::new();
    let s = FORMATS.get_or_init(|| {
        let caps = freerar_core::format_capabilities();
        let json = serde_json::to_string(&caps).unwrap_or_else(|_| "[]".into());
        to_cstring(&json)
    });
    s.as_ptr()
}

#[no_mangle]
pub extern "C" fn fr_capabilities_json(format_id: *const c_char) -> *const c_char {
    let id = if format_id.is_null() { String::new() } else { unsafe { CStr::from_ptr(format_id) }.to_string_lossy().into_owned() };
    let json = match FormatId::parse(&id) {
        Some(f) => serde_json::to_string(&f.descriptor()).unwrap_or_else(|_| "{}".into()),
        None => "{}".into(),
    };
    CAP_JSON.with(|c| {
        *c.borrow_mut() = to_cstring(&json);
        c.borrow().as_ptr()
    })
}

#[no_mangle]
pub extern "C" fn fr_last_error() -> *const c_char {
    LAST_ERROR.with(|e| e.borrow().as_ptr())
}

#[no_mangle]
pub extern "C" fn fr_engine_new() -> *mut FrEngine {
    Box::into_raw(Box::new(FrEngine { _private: 0 }))
}

#[no_mangle]
pub extern "C" fn fr_engine_free(engine: *mut FrEngine) {
    if !engine.is_null() {
        unsafe {
            drop(Box::from_raw(engine));
        }
    }
}

#[no_mangle]
pub extern "C" fn fr_task_start(
    _engine: *mut FrEngine,
    request_json: *const c_char,
    ask: Option<FrAskOverwriteCb>,
    prog: Option<FrProgressCb>,
    done: Option<FrDoneCb>,
    user: *mut c_void,
) -> *mut FrTask {
    freerar_core::init_locale();
    let cancel = CancelToken::new();
    let cancel_thread = cancel.clone();
    let req_str = if request_json.is_null() { String::new() } else { unsafe { CStr::from_ptr(request_json) }.to_string_lossy().into_owned() };
    let user_ptr = UserPtr(user);
    let handle = std::thread::spawn(move || {
        let outcome = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
            let req: Request = match serde_json::from_str(&req_str) {
                Ok(r) => r,
                Err(e) => {
                    let msg = format!("invalid request JSON: {e}");
                    return Err((2, msg));
                }
            };
            execute(req, cancel_thread, ask, prog, user_ptr)
        }));
        let (code, result_json, error) = match outcome {
            Ok(Ok(json)) => (0i32, json, String::new()),
            Ok(Err((code, msg))) => {
                let json = serde_json::json!({"ok": false, "cancelled": false, "code": code, "error": msg}).to_string();
                (code, json, msg)
            }
            Err(_) => {
                let msg = "internal error in FreeRAR core".to_string();
                let json = serde_json::json!({"ok": false, "cancelled": false, "code": 7, "error": msg}).to_string();
                (7, json, msg)
            }
        };
        let c_json = to_cstring(&result_json);
        let c_err = to_cstring(&error);
        if let Some(cb) = done {
            cb(user_ptr.0, code, c_json.as_ptr(), c_err.as_ptr());
        }
    });
    let task = FrTask { cancel, join: Mutex::new(Some(handle)) };
    Box::into_raw(Box::new(task))
}

#[no_mangle]
pub extern "C" fn fr_task_cancel(task: *mut FrTask) {
    if !task.is_null() {
        let t = unsafe { &*task };
        t.cancel.cancel();
    }
}

#[no_mangle]
pub extern "C" fn fr_task_free(task: *mut FrTask) {
    if task.is_null() {
        return;
    }
    let boxed = unsafe { Box::from_raw(task) };
    if let Ok(mut guard) = boxed.join.lock() {
        if let Some(handle) = guard.take() {
            let _ = handle.join();
        }
    }
    drop(boxed);
}

#[allow(dead_code)]
fn _keep_panic_guard(_: Arc<()>) {}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn version_and_formats_are_non_empty() {
        let v = unsafe { CStr::from_ptr(fr_version()) }.to_string_lossy().into_owned();
        assert!(!v.is_empty());
        let f = unsafe { CStr::from_ptr(fr_formats_json()) }.to_string_lossy().into_owned();
        assert!(f.contains("\"zip\""));
    }
}
