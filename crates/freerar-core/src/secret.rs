// FreeRAR core — secret strings that never leak into logs or debug output
// SPDX-License-Identifier: GPL-3.0-or-later

use std::fmt;
use zeroize::Zeroize;

/// A password wrapper: redacted in Debug/Display and zeroized on drop.
#[derive(Clone, Default)]
pub struct SecretString {
    inner: String,
}

impl SecretString {
    pub fn new(s: impl Into<String>) -> Self {
        Self { inner: s.into() }
    }
    pub fn as_str(&self) -> &str {
        &self.inner
    }
    pub fn is_empty(&self) -> bool {
        self.inner.is_empty()
    }
    pub fn len(&self) -> usize {
        self.inner.len()
    }
}

impl From<String> for SecretString {
    fn from(s: String) -> Self {
        Self { inner: s }
    }
}

impl From<&str> for SecretString {
    fn from(s: &str) -> Self {
        Self { inner: s.to_owned() }
    }
}

impl fmt::Debug for SecretString {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("SecretString(\"***\")")
    }
}

impl fmt::Display for SecretString {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("***")
    }
}

impl Drop for SecretString {
    fn drop(&mut self) {
        self.inner.zeroize();
    }
}
