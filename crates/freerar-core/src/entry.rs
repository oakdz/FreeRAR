// FreeRAR core — archive entry metadata and formatting helpers
// SPDX-License-Identifier: GPL-3.0-or-later

use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub struct Entry {
    pub path: String,
    pub size: i64,
    pub mtime: i64,
    pub mode: u32,
    pub is_dir: bool,
    pub is_symlink: bool,
    pub is_encrypted: bool,
    pub symlink: String,
}

/// Unix-like mode string: "-rw-r--r--", "drwxr-xr-x", "lrwxrwxrwx".
pub fn mode_string(mode: u32) -> String {
    let mut s = [b'-'; 10];
    match mode & 0o170000 {
        0o040000 => s[0] = b'd',
        0o120000 => s[0] = b'l',
        0o020000 => s[0] = b'c',
        0o060000 => s[0] = b'b',
        0o010000 => s[0] = b'p',
        0o140000 => s[0] = b's',
        _ => {}
    }
    let rwx = b"rwxrwxrwx";
    for i in 0..9 {
        if mode & (1 << (8 - i)) != 0 {
            s[i + 1] = rwx[i];
        }
    }
    if mode & 0o4000 != 0 {
        s[3] = if s[3] == b'x' { b's' } else { b'S' };
    }
    if mode & 0o2000 != 0 {
        s[6] = if s[6] == b'x' { b's' } else { b'S' };
    }
    if mode & 0o1000 != 0 {
        s[9] = if s[9] == b'x' { b't' } else { b'T' };
    }
    String::from_utf8_lossy(&s).into_owned()
}

/// Formats a unix timestamp as "YYYY-MM-DD HH:MM" in local time.
pub fn format_time(t: i64) -> String {
    if t <= 0 {
        return "-".into();
    }
    #[cfg(unix)]
    {
        let tt = t as libc::time_t;
        let mut tm: libc::tm = unsafe { std::mem::zeroed() };
        let ok = unsafe { !libc::localtime_r(&tt, &mut tm).is_null() };
        if ok {
            return format!(
                "{:04}-{:02}-{:02} {:02}:{:02}",
                tm.tm_year + 1900,
                tm.tm_mon + 1,
                tm.tm_mday,
                tm.tm_hour,
                tm.tm_min
            );
        }
    }
    // Fallback: UTC civil date.
    let days = t.div_euclid(86400);
    let secs = t.rem_euclid(86400);
    let (y, m, d) = civil_from_days(days);
    format!("{:04}-{:02}-{:02} {:02}:{:02}", y, m, d, secs / 3600, (secs % 3600) / 60)
}

fn civil_from_days(z: i64) -> (i64, u32, u32) {
    let z = z + 719468;
    let era = if z >= 0 { z } else { z - 146096 } / 146097;
    let doe = (z - era * 146097) as u64;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    let y = yoe as i64 + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = (doy - (153 * mp + 2) / 5 + 1) as u32;
    let m = if mp < 10 { mp + 3 } else { mp - 9 } as u32;
    (y + if m <= 2 { 1 } else { 0 }, m, d)
}
