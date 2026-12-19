// FreeRAR core — structured errors and stable exit codes
// SPDX-License-Identifier: GPL-3.0-or-later

use std::fmt;

/// Stable error taxonomy shared by the CLI (exit codes) and the FFI (JSON).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(i32)]
pub enum ErrorCode {
    Ok = 0,
    General = 1,
    Usage = 2,
    Unsupported = 3,
    Corrupt = 4,
    BadPassword = 5,
    Blocked = 6,
    Internal = 7,
}

impl ErrorCode {
    pub fn as_i32(self) -> i32 {
        self as i32
    }
}

#[derive(Debug)]
pub struct FreerarError {
    pub code: ErrorCode,
    pub message: String,
    pub source: Option<Box<dyn std::error::Error + Send + Sync>>,
}

impl FreerarError {
    pub fn new(code: ErrorCode, message: impl Into<String>) -> Self {
        Self { code, message: message.into(), source: None }
    }
    pub fn general(message: impl Into<String>) -> Self {
        Self::new(ErrorCode::General, message)
    }
    pub fn usage(message: impl Into<String>) -> Self {
        Self::new(ErrorCode::Usage, message)
    }
    pub fn unsupported(message: impl Into<String>) -> Self {
        Self::new(ErrorCode::Unsupported, message)
    }
    pub fn corrupt(message: impl Into<String>) -> Self {
        Self::new(ErrorCode::Corrupt, message)
    }
    pub fn bad_password(message: impl Into<String>) -> Self {
        Self::new(ErrorCode::BadPassword, message)
    }
    pub fn blocked(message: impl Into<String>) -> Self {
        Self::new(ErrorCode::Blocked, message)
    }
    pub fn with_source(mut self, source: impl std::error::Error + Send + Sync + 'static) -> Self {
        self.source = Some(Box::new(source));
        self
    }
    /// True for the sentinel used to signal user cancellation internally.
    pub fn is_cancelled(&self) -> bool {
        self.message == "Cancelled"
    }
}

impl fmt::Display for FreerarError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{}", self.message)
    }
}

impl std::error::Error for FreerarError {}

pub type Result<T> = std::result::Result<T, FreerarError>;
