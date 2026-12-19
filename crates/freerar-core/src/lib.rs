// FreeRAR core — one engine shared by the `frar` CLI and the Qt/QML GUI
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Safe Rust by default. All `unsafe` code lives in `libarchive` (FFI wrapper)
// and tiny time-conversion helpers in `zip_native`/`entry`.

pub mod entry;
pub mod error;
pub mod format;
pub mod fr_native;
pub mod libarchive;
pub mod ops;
pub mod options;
pub mod progress;
pub mod secret;
pub mod security;
pub mod xar_native;
pub mod zip_native;

pub use entry::Entry;
pub use error::{ErrorCode, FreerarError, Result};
pub use format::{FormatCapabilities, FormatDescriptor, FormatId, Support};
pub use options::{
    CreateItem, CreateOptions, CreateSource, ExtractOptions, ListResult, OverwritePolicy,
    ReadEntryResult, ResultInfo, WriteCrypto,
};
pub use progress::{CancelToken, OpContext, Progress};
pub use secret::SecretString;

pub const VERSION: &str = env!("CARGO_PKG_VERSION");

/// libarchive converts non-ASCII member names through the process locale.
/// Call once at program/FFI startup (idempotent).
pub fn init_locale() {
    use std::sync::Once;
    static ONCE: Once = Once::new();
    ONCE.call_once(|| {
        #[cfg(unix)]
        unsafe {
            libc::setlocale(libc::LC_ALL, b"\0".as_ptr() as *const libc::c_char);
        }
    });
}

/// Registry of writable formats with capabilities (for `frar formats` and FFI).
pub fn format_capabilities() -> Vec<FormatDescriptor> {
    FormatId::descriptors()
}

/// Human readable size (re-export convenience).
pub fn human_size(bytes: u64) -> String {
    format::human_size(bytes)
}

/// Quick self-check of crypto primitives (AES-256 + PBKDF2 vectors).
pub fn crypto_self_test() -> bool {
    zip_native::aes_self_test()
}
