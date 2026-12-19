// FreeRAR core — path sanitisation, pattern matching and link containment
// SPDX-License-Identifier: GPL-3.0-or-later

use std::path::{Component, Path, PathBuf};

const WINDOWS_RESERVED: [&str; 22] = [
    "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8",
    "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
];

/// Normalise an archive member name into a relative path that cannot escape the
/// extraction directory. Returns None for absolute-only, drive-qualified,
/// ".."-containing, NUL-containing, colon-containing or reserved Windows names
/// (and for empty results such as "./").
pub fn sanitize_entry_path(raw: &str) -> Option<String> {
    if raw.contains('\0') {
        return None;
    }
    let mut s = raw.replace('\\', "/");
    // Strip a Windows drive prefix like "C:".
    let b = s.as_bytes();
    if b.len() >= 2 && b[0].is_ascii_alphabetic() && b[1] == b':' {
        s.drain(0..2);
    }
    let mut parts: Vec<&str> = Vec::new();
    for part in s.split('/') {
        if part.is_empty() || part == "." {
            continue;
        }
        if part == ".." {
            return None;
        }
        if part.contains(':') {
            return None;
        }
        // Cross-platform safety: reject Windows reserved device names and names
        // ending in dots/spaces (silently rewritten by Win32 and used in tricks).
        if part.ends_with('.') || part.ends_with(' ') {
            return None;
        }
        let trimmed = part.trim_end_matches(['.', ' ']);
        if trimmed.is_empty() {
            return None;
        }
        let stem = trimmed.split('.').next().unwrap_or(trimmed).to_ascii_uppercase();
        if WINDOWS_RESERVED.contains(&stem.as_str()) {
            return None;
        }
        parts.push(part);
    }
    if parts.is_empty() {
        return None;
    }
    Some(parts.join("/"))
}

/// Lexical containment check for symlink targets: the target must be relative
/// and must not climb above the extraction root.
pub fn symlink_stays_inside(clean_link_path: &str, link_target: &str) -> bool {
    if link_target.is_empty() || link_target.contains('\0') {
        return false;
    }
    let t = link_target.replace('\\', "/");
    if t.starts_with('/') {
        return false;
    }
    let tb = t.as_bytes();
    if tb.len() >= 2 && tb[0].is_ascii_alphabetic() && tb[1] == b':' {
        return false;
    }
    let parent = Path::new(clean_link_path).parent().unwrap_or_else(|| Path::new(""));
    let mut depth: i32 = 0;
    let combined = parent.join(&t);
    for c in combined.components() {
        match c {
            Component::ParentDir => {
                depth -= 1;
                if depth < 0 {
                    return false;
                }
            }
            Component::Normal(_) => depth += 1,
            Component::CurDir => {}
            Component::RootDir | Component::Prefix(_) => return false,
        }
    }
    true
}

/// Joins an already-sanitised relative path onto the destination directory.
pub fn clean_path_join(dest: &Path, clean: &str) -> PathBuf {
    let mut out = dest.to_path_buf();
    for part in clean.split('/') {
        if !part.is_empty() {
            out.push(part);
        }
    }
    out
}

/// Wildcard matcher: `*` matches any sequence (including '/'), `?` one character.
pub fn glob_match(pattern: &str, text: &str) -> bool {
    let p: Vec<char> = pattern.chars().collect();
    let t: Vec<char> = text.chars().collect();
    let (mut pi, mut ti) = (0usize, 0usize);
    let mut star: Option<usize> = None;
    let mut mark = 0usize;
    while ti < t.len() {
        if pi < p.len() && (p[pi] == '?' || p[pi] == t[ti]) {
            pi += 1;
            ti += 1;
        } else if pi < p.len() && p[pi] == '*' {
            star = Some(pi);
            pi += 1;
            mark = ti;
        } else if let Some(sp) = star {
            pi = sp + 1;
            mark += 1;
            ti = mark;
        } else {
            return false;
        }
    }
    while pi < p.len() && p[pi] == '*' {
        pi += 1;
    }
    pi == p.len()
}

/// Include/exclude pattern matching. Empty patterns match everything. A leading
/// '=' means literal exact match (plus children when it names a folder). A
/// pattern names a folder and everything under it when it matches a prefix.
pub fn matches_any(patterns: &[String], path: &str) -> bool {
    if patterns.is_empty() {
        return true;
    }
    let clean = path.trim_end_matches('/');
    let base = clean.rsplit('/').next().unwrap_or(clean);
    for raw in patterns {
        if raw.is_empty() {
            continue;
        }
        if let Some(lit) = raw.strip_prefix('=') {
            if clean == lit {
                return true;
            }
            if clean.len() > lit.len() && clean.starts_with(lit) && clean.as_bytes()[lit.len()] == b'/' {
                return true;
            }
            continue;
        }
        if glob_match(raw, clean) || glob_match(raw, base) {
            return true;
        }
        let pref = raw.trim_end_matches('/');
        if !pref.is_empty()
            && clean.len() > pref.len()
            && clean.starts_with(pref)
            && clean.as_bytes()[pref.len()] == b'/'
        {
            return true;
        }
        if !pref.is_empty() && glob_match(&format!("{pref}/*"), clean) {
            return true;
        }
    }
    false
}

/// Pick the first free "stem (N).ext" name next to `target`.
pub fn unique_name_utf8(target: &Path) -> PathBuf {
    let parent = target.parent().unwrap_or_else(|| Path::new(""));
    let stem = target.file_stem().and_then(|s| s.to_str()).unwrap_or("file");
    let ext = target.extension().and_then(|s| s.to_str());
    for n in 1..100_000 {
        let candidate = match ext {
            Some(e) => format!("{stem} ({n}).{e}"),
            None => format!("{stem} ({n})"),
        };
        let p = if parent.as_os_str().is_empty() { PathBuf::from(&candidate) } else { parent.join(&candidate) };
        if std::fs::symlink_metadata(&p).is_err() {
            return p;
        }
    }
    target.to_path_buf()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn traversal_is_rejected() {
        assert_eq!(sanitize_entry_path("docs/a.txt").as_deref(), Some("docs/a.txt"));
        assert_eq!(sanitize_entry_path("../evil.txt"), None);
        assert_eq!(sanitize_entry_path("a/../../evil.txt"), None);
        assert_eq!(sanitize_entry_path("a/./b.txt").as_deref(), Some("a/b.txt"));
        assert_eq!(sanitize_entry_path("/etc/passwd").as_deref(), Some("etc/passwd"));
        assert_eq!(sanitize_entry_path("C:\\Windows\\evil.dll").as_deref(), Some("Windows/evil.dll"));
        assert_eq!(sanitize_entry_path("file:stream"), None);
        assert_eq!(sanitize_entry_path("./"), None);
        assert_eq!(sanitize_entry_path("CON"), None);
        assert_eq!(sanitize_entry_path("dir/NUL.txt"), None);
        assert_eq!(sanitize_entry_path("trailing."), None);
        assert_eq!(sanitize_entry_path("a\0b"), None);
    }

    #[test]
    fn symlink_containment() {
        assert!(symlink_stays_inside("a/link", "b.txt"));
        assert!(symlink_stays_inside("a/b/link", "../c.txt"));
        assert!(!symlink_stays_inside("a/link", "../../outside"));
        assert!(!symlink_stays_inside("link", "../outside"));
        assert!(!symlink_stays_inside("a/link", "/etc/passwd"));
        assert!(!symlink_stays_inside("a/link", "C:\\Windows\\x"));
    }

    #[test]
    fn glob_and_patterns() {
        assert!(glob_match("*.txt", "docs/a.txt"));
        assert!(glob_match("src/*", "src/a/b.txt"));
        assert!(glob_match("a?c", "abc"));
        assert!(!glob_match("*.txt", "a.pdf"));
        let pats = vec!["src/sub".to_string()];
        assert!(matches_any(&pats, "src/sub/a.txt"));
        assert!(matches_any(&pats, "src/sub"));
        assert!(!matches_any(&pats, "src/other.txt"));
        let exact = vec!["=src/sub/a.txt".to_string()];
        assert!(matches_any(&exact, "src/sub/a.txt"));
        assert!(!matches_any(&exact, "src/sub/other.txt"));
        let exact_dir = vec!["=src/sub".to_string()];
        assert!(matches_any(&exact_dir, "src/sub/a.txt"));
        assert!(!matches_any(&exact_dir, "src/subway/a.txt"));
        assert!(matches_any(&[], "anything"));
    }
}
