// FreeRAR core — option and result structures
// SPDX-License-Identifier: GPL-3.0-or-later

use std::path::PathBuf;

use serde::{Deserialize, Serialize};

use crate::entry::Entry;
use crate::error::ErrorCode;
use crate::format::FormatId;
use crate::secret::SecretString;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum OverwritePolicy {
    Ask,
    Overwrite,
    Skip,
    Rename,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum WriteCrypto {
    None,
    Aes256,
    ZipCrypto,
}

impl Default for WriteCrypto {
    fn default() -> Self {
        WriteCrypto::None
    }
}

#[derive(Debug, Clone, Copy, Default, Serialize, Deserialize)]
pub struct Limits {
    /// 0 = unlimited
    pub max_entries: u64,
    /// 0 = unlimited
    pub max_total_bytes: u64,
    /// 0 = unlimited
    pub max_file_bytes: u64,
    /// Compression ratio threshold for warning (0 = disabled)
    pub max_ratio: u64,
}

#[derive(Debug, Clone)]
pub struct CreateOptions {
    pub format: FormatId,
    pub level: i32,
    pub follow_symlinks: bool,
    pub excludes: Vec<String>,
    pub password: Option<SecretString>,
    pub crypto: WriteCrypto,
}

impl Default for CreateOptions {
    fn default() -> Self {
        Self {
            format: FormatId::SevenZip,
            level: 5,
            follow_symlinks: false,
            excludes: Vec::new(),
            password: None,
            crypto: WriteCrypto::None,
        }
    }
}

#[derive(Debug, Clone)]
pub struct ExtractOptions {
    pub destination: PathBuf,
    pub overwrite: OverwritePolicy,
    pub include_patterns: Vec<String>,
    pub preserve_permissions: bool,
    pub preserve_mtime: bool,
    pub no_symlinks: bool,
    pub password: Option<SecretString>,
    pub limits: Limits,
}

impl Default for ExtractOptions {
    fn default() -> Self {
        Self {
            destination: PathBuf::from("."),
            overwrite: OverwritePolicy::Ask,
            include_patterns: Vec::new(),
            preserve_permissions: true,
            preserve_mtime: true,
            no_symlinks: false,
            password: None,
            limits: Limits::default(),
        }
    }
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub struct ResultInfo {
    pub ok: bool,
    pub cancelled: bool,
    pub code: i32,
    pub error: String,
    pub entries: i32,
    pub skipped: i32,
    pub bytes: u64,
}

impl ResultInfo {
    pub fn ok(entries: i32, skipped: i32, bytes: u64) -> Self {
        Self { ok: true, cancelled: false, code: 0, error: String::new(), entries, skipped, bytes }
    }
    pub fn from_error(e: &crate::error::FreerarError) -> Self {
        Self {
            ok: false,
            cancelled: e.is_cancelled(),
            code: e.code.as_i32(),
            error: e.message.clone(),
            entries: 0,
            skipped: 0,
            bytes: 0,
        }
    }
    pub fn from_code(code: ErrorCode, msg: &str) -> Self {
        Self { ok: false, cancelled: false, code: code.as_i32(), error: msg.to_owned(), entries: 0, skipped: 0, bytes: 0 }
    }
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub struct ListResult {
    pub ok: bool,
    pub code: i32,
    pub error: String,
    pub entries: Vec<Entry>,
    pub total_size: u64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ReadEntryResult {
    pub ok: bool,
    pub code: i32,
    pub error: String,
    pub full_size: u64,
    pub truncated: bool,
    pub is_symlink: bool,
    pub data: String, // base64-encoded bytes (FFI-friendly)
}

impl Default for ReadEntryResult {
    fn default() -> Self {
        Self {
            ok: false,
            code: ErrorCode::General.as_i32(),
            error: String::new(),
            full_size: 0,
            truncated: false,
            is_symlink: false,
            data: String::new(),
        }
    }
}

/// One filesystem item collected for creation (or a synthetic in-memory entry).
#[derive(Debug, Clone)]
pub enum CreateSource {
    File(PathBuf),
    Dir,
    Symlink(String), // link target text
    Synthetic(Vec<u8>),
}

#[derive(Debug, Clone)]
pub struct CreateItem {
    pub name: String,
    pub source: CreateSource,
    pub mode: u32,
    pub mtime: i64,
    pub size: u64,
}

