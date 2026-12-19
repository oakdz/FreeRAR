// FreeRAR core — progress reporting, cancellation and operation context
// SPDX-License-Identifier: GPL-3.0-or-later

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;

use serde::Serialize;

use crate::options::OverwritePolicy;

#[derive(Debug, Clone, Default)]
pub struct CancelToken(Arc<AtomicBool>);

impl CancelToken {
    pub fn new() -> Self {
        Self(Arc::new(AtomicBool::new(false)))
    }
    pub fn cancel(&self) {
        self.0.store(true, Ordering::Relaxed);
    }
    pub fn is_cancelled(&self) -> bool {
        self.0.load(Ordering::Relaxed)
    }
}

#[derive(Debug, Clone, Serialize)]
pub struct Progress {
    pub entry_index: u32,
    pub entry_count: u32,
    pub bytes_done: u64,
    pub bytes_total: u64,
    pub current: String,
}

pub type ProgressFn = Box<dyn Fn(&Progress) + Send + Sync>;
pub type AskOverwriteFn = Box<dyn Fn(&str, u64) -> OverwritePolicy + Send + Sync>;

/// Everything an operation needs from its caller besides the options.
pub struct OpContext {
    pub cancel: CancelToken,
    pub progress: Option<ProgressFn>,
    pub ask_overwrite: Option<AskOverwriteFn>,
}

impl Default for OpContext {
    fn default() -> Self {
        Self { cancel: CancelToken::new(), progress: None, ask_overwrite: None }
    }
}

impl OpContext {
    pub fn new() -> Self {
        Self::default()
    }
    pub fn emit(&self, p: Progress) {
        if let Some(cb) = &self.progress {
            cb(&p);
        }
    }
    /// Returns true when the user asked to cancel.
    pub fn cancelled(&self) -> bool {
        self.cancel.is_cancelled()
    }
    /// Resolve the overwrite policy when a target already exists.
    pub fn resolve_overwrite(&self, path: &str, size: u64, configured: OverwritePolicy) -> OverwritePolicy {
        if configured != OverwritePolicy::Ask {
            return configured;
        }
        match &self.ask_overwrite {
            Some(cb) => {
                let p = cb(path, size);
                if p == OverwritePolicy::Ask {
                    OverwritePolicy::Skip
                } else {
                    p
                }
            }
            None => OverwritePolicy::Skip,
        }
    }
}
