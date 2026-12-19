// FreeRAR core — format identifiers and capability registry
// SPDX-License-Identifier: GPL-3.0-or-later

use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum FormatId {
    #[serde(rename = "7z")]
    SevenZip,
    Zip,
    Jar,
    Tar,
    #[serde(rename = "tar.gz")]
    TarGz,
    #[serde(rename = "tar.xz")]
    TarXz,
    #[serde(rename = "tar.bz2")]
    TarBz2,
    #[serde(rename = "tar.zst")]
    TarZst,
    #[serde(rename = "tar.lz4")]
    TarLz4,
    Gz,
    Bz2,
    Xz,
    Zst,
    Lz4,
    Cpio,
    Ar,
    Iso,
    Xar,
    Fr,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Support {
    Yes,
    No,
    ReadOnly,
    ExternalTool,
    Planned,
}

#[derive(Debug, Clone, Copy, Serialize)]
pub struct FormatCapabilities {
    pub read: Support,
    pub extract: Support,
    pub create: Support,
    pub update: Support,
    pub encrypt_read: Support,
    pub encrypt_write: Support,
    pub test: Support,
    pub multi_volume_read: Support,
    pub multi_volume_write: Support,
}

impl FormatCapabilities {
    fn writable(encrypt: bool) -> Self {
        Self {
            read: Support::Yes,
            extract: Support::Yes,
            create: Support::Yes,
            update: Support::ReadOnly, // rewrite-based; see docs/ARCHITECTURE-RUST.md
            encrypt_read: if encrypt { Support::Yes } else { Support::No },
            encrypt_write: if encrypt { Support::Yes } else { Support::No },
            test: Support::Yes,
            multi_volume_read: Support::No,
            multi_volume_write: Support::No,
        }
    }
}

#[derive(Debug, Clone, Copy, Serialize)]
pub struct FormatDescriptor {
    pub id: FormatId,
    pub name: &'static str,
    pub extension: &'static str,
    pub description: &'static str,
    pub single_file: bool,
    pub encrypt: bool,
    pub capabilities: FormatCapabilities,
}

impl FormatId {
    pub const ALL: [FormatId; 19] = [
        FormatId::SevenZip,
        FormatId::Zip,
        FormatId::Jar,
        FormatId::Tar,
        FormatId::TarGz,
        FormatId::TarXz,
        FormatId::TarBz2,
        FormatId::TarZst,
        FormatId::TarLz4,
        FormatId::Gz,
        FormatId::Bz2,
        FormatId::Xz,
        FormatId::Zst,
        FormatId::Lz4,
        FormatId::Cpio,
        FormatId::Ar,
        FormatId::Iso,
        FormatId::Xar,
        FormatId::Fr,
    ];

    pub fn as_str(self) -> &'static str {
        match self {
            FormatId::SevenZip => "7z",
            FormatId::Zip => "zip",
            FormatId::Jar => "jar",
            FormatId::Tar => "tar",
            FormatId::TarGz => "tar.gz",
            FormatId::TarXz => "tar.xz",
            FormatId::TarBz2 => "tar.bz2",
            FormatId::TarZst => "tar.zst",
            FormatId::TarLz4 => "tar.lz4",
            FormatId::Gz => "gz",
            FormatId::Bz2 => "bz2",
            FormatId::Xz => "xz",
            FormatId::Zst => "zst",
            FormatId::Lz4 => "lz4",
            FormatId::Cpio => "cpio",
            FormatId::Ar => "ar",
            FormatId::Iso => "iso",
            FormatId::Xar => "xar",
            FormatId::Fr => "fr",
        }
    }

    pub fn extension(self) -> &'static str {
        match self {
            FormatId::SevenZip => ".7z",
            FormatId::Zip => ".zip",
            FormatId::Jar => ".jar",
            FormatId::Tar => ".tar",
            FormatId::TarGz => ".tar.gz",
            FormatId::TarXz => ".tar.xz",
            FormatId::TarBz2 => ".tar.bz2",
            FormatId::TarZst => ".tar.zst",
            FormatId::TarLz4 => ".tar.lz4",
            FormatId::Gz => ".gz",
            FormatId::Bz2 => ".bz2",
            FormatId::Xz => ".xz",
            FormatId::Zst => ".zst",
            FormatId::Lz4 => ".lz4",
            FormatId::Cpio => ".cpio",
            FormatId::Ar => ".ar",
            FormatId::Iso => ".iso",
            FormatId::Xar => ".xar",
            FormatId::Fr => ".fr",
        }
    }

    pub fn description(self) -> &'static str {
        match self {
            FormatId::SevenZip => "7-Zip archive (.7z)",
            FormatId::Zip => "ZIP archive (.zip)",
            FormatId::Jar => "Java archive (.jar)",
            FormatId::Tar => "Tar archive (.tar)",
            FormatId::TarGz => "Gzip-compressed tar (.tar.gz)",
            FormatId::TarXz => "XZ-compressed tar (.tar.xz)",
            FormatId::TarBz2 => "Bzip2-compressed tar (.tar.bz2)",
            FormatId::TarZst => "Zstandard-compressed tar (.tar.zst)",
            FormatId::TarLz4 => "LZ4-compressed tar (.tar.lz4)",
            FormatId::Gz => "Gzip-compressed file (.gz)",
            FormatId::Bz2 => "Bzip2-compressed file (.bz2)",
            FormatId::Xz => "XZ-compressed file (.xz)",
            FormatId::Zst => "Zstandard-compressed file (.zst)",
            FormatId::Lz4 => "LZ4-compressed file (.lz4)",
            FormatId::Cpio => "Cpio archive (.cpio)",
            FormatId::Ar => "Unix ar archive (.ar)",
            FormatId::Iso => "ISO 9660 disc image (.iso)",
            FormatId::Xar => "XAR archive (.xar)",
            FormatId::Fr => "FreeRAR archive (.fr)",
        }
    }

    pub fn is_single_file(self) -> bool {
        matches!(
            self,
            FormatId::Gz | FormatId::Bz2 | FormatId::Xz | FormatId::Zst | FormatId::Lz4
        )
    }

    pub fn can_encrypt(self) -> bool {
        matches!(self, FormatId::Zip | FormatId::Jar)
    }

    pub fn capabilities(self) -> FormatCapabilities {
        FormatCapabilities::writable(self.can_encrypt())
    }

    pub fn descriptor(self) -> FormatDescriptor {
        FormatDescriptor {
            id: self,
            name: self.as_str(),
            extension: self.extension(),
            description: self.description(),
            single_file: self.is_single_file(),
            encrypt: self.can_encrypt(),
            capabilities: self.capabilities(),
        }
    }

    pub fn parse(text: &str) -> Option<FormatId> {
        let s = text.trim().to_ascii_lowercase();
        Some(match s.as_str() {
            "7z" | "7zip" | "7-zip" => FormatId::SevenZip,
            "zip" => FormatId::Zip,
            "jar" => FormatId::Jar,
            "tar" => FormatId::Tar,
            "tar.gz" | "tgz" | "targz" => FormatId::TarGz,
            "tar.xz" | "txz" | "tarxz" => FormatId::TarXz,
            "tar.bz2" | "tbz2" | "tbz" | "tarbz2" => FormatId::TarBz2,
            "tar.zst" | "tzst" | "tarzst" | "tar.zstd" => FormatId::TarZst,
            "tar.lz4" | "tarlz4" => FormatId::TarLz4,
            "gz" | "gzip" => FormatId::Gz,
            "bz2" | "bzip2" => FormatId::Bz2,
            "xz" => FormatId::Xz,
            "zst" | "zstd" => FormatId::Zst,
            "lz4" => FormatId::Lz4,
            "cpio" => FormatId::Cpio,
            "ar" => FormatId::Ar,
            "iso" | "iso9660" => FormatId::Iso,
            "xar" => FormatId::Xar,
            "fr" | "freerar" => FormatId::Fr,
            _ => return None,
        })
    }

    pub fn from_extension(path: &str) -> Option<FormatId> {
        let s = path.trim().to_ascii_lowercase();
        // Compound extensions first.
        if s.ends_with(".tar.gz") || s.ends_with(".tgz") {
            return Some(FormatId::TarGz);
        }
        if s.ends_with(".tar.xz") || s.ends_with(".txz") {
            return Some(FormatId::TarXz);
        }
        if s.ends_with(".tar.bz2") || s.ends_with(".tbz2") || s.ends_with(".tbz") {
            return Some(FormatId::TarBz2);
        }
        if s.ends_with(".tar.zst") || s.ends_with(".tzst") {
            return Some(FormatId::TarZst);
        }
        if s.ends_with(".tar.lz4") {
            return Some(FormatId::TarLz4);
        }
        const TABLE: [(&str, FormatId); 19] = [
            (".tar", FormatId::Tar),
            (".7z", FormatId::SevenZip),
            (".jar", FormatId::Jar),
            (".zip", FormatId::Zip),
            (".cpio", FormatId::Cpio),
            (".ar", FormatId::Ar),
            (".iso", FormatId::Iso),
            (".xar", FormatId::Xar),
            (".fr", FormatId::Fr),
            (".gzip", FormatId::Gz),
            (".gz", FormatId::Gz),
            (".bzip2", FormatId::Bz2),
            (".bz2", FormatId::Bz2),
            (".xz", FormatId::Xz),
            (".zstd", FormatId::Zst),
            (".zst", FormatId::Zst),
            (".lz4", FormatId::Lz4),
            (".lzma", FormatId::SevenZip), // never used for writing inference below
            (".lz", FormatId::SevenZip),
        ];
        for (ext, id) in TABLE {
            if s.ends_with(ext) {
                // .lzma/.lz are read-only; reject for creation inference.
                if ext == ".lzma" || ext == ".lz" {
                    return None;
                }
                return Some(id);
            }
        }
        None
    }

    pub fn descriptors() -> Vec<FormatDescriptor> {
        FormatId::ALL.iter().map(|f| f.descriptor()).collect()
    }
}

/// True if the name ends in an extension of any format the reader accepts,
/// including read-only formats such as .rar, .deb, .apk, .docx, ...
pub fn has_archive_extension(path: &str) -> bool {
    if FormatId::from_extension(path).is_some() {
        return true;
    }
    let s = path.trim().to_ascii_lowercase();
    const READ_ONLY: [&str; 24] = [
        ".rar", ".r00", ".cab", ".lha", ".lzh", ".war", ".ear", ".apk", ".ipa", ".epub", ".odt",
        ".ods", ".odp", ".docx", ".xlsx", ".pptx", ".deb", ".rpm", ".mtree", ".warc", ".lzma",
        ".lzip", ".lz", ".z",
    ];
    READ_ONLY.iter().any(|e| s.ends_with(e))
}

/// Human readable size using binary units.
pub fn human_size(bytes: u64) -> String {
    const UNITS: [&str; 6] = ["B", "KiB", "MiB", "GiB", "TiB", "PiB"];
    let mut v = bytes as f64;
    let mut u = 0;
    while v >= 1024.0 && u < UNITS.len() - 1 {
        v /= 1024.0;
        u += 1;
    }
    if u == 0 {
        format!("{bytes} B")
    } else {
        format!("{:.1} {}", v, UNITS[u])
    }
}
