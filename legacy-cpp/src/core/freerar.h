// FreeRAR — cross-platform archive engine (core API)
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Backed by libarchive plus a built-in ZIP engine for AES / ZipCrypto
// encrypted ZIP and JAR archives. All functions are synchronous and
// thread-safe when called concurrently on different archives.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace freerar {

inline constexpr const char* kVersion = "0.2.0";

enum class Format {
    // Multi-file archive formats
    SevenZip, // .7z
    Zip,      // .zip
    Jar,      // .jar (ZIP container + automatic META-INF/MANIFEST.MF)
    Tar,      // .tar
    TarGz,    // .tar.gz / .tgz
    TarXz,    // .tar.xz / .txz
    TarBz2,   // .tar.bz2 / .tbz2
    TarZst,   // .tar.zst / .tzst
    TarLz4,   // .tar.lz4
    Cpio,     // .cpio (SVR4 newc)
    Ar,       // .ar (GNU/SVR4)
    Iso,      // .iso (ISO 9660)
    Xar,      // .xar
    // Single-file compression formats
    Gz,       // .gz
    Bz2,      // .bz2
    Xz,       // .xz
    Zst,      // .zst
    Lz4,      // .lz4
};

enum class OverwritePolicy {
    Ask,        // delegate to the OverwriteFn; core falls back to Skip
    Overwrite,  // replace existing entry
    Skip,       // keep existing entry
    Rename,     // write as "name (1).ext"
};

// Stable CLI exit codes (see docs/CLI.md).
enum class ErrorCode {
    Ok = 0,
    General = 1,
    Usage = 2,
    Unsupported = 3,
    Corrupt = 4,
    BadPassword = 5,
    Blocked = 6,
};

struct Result {
    bool ok = true;
    bool cancelled = false;
    ErrorCode code = ErrorCode::Ok;
    std::string error;
    int entries = 0;    // entries written / extracted
    int skipped = 0;    // entries skipped (unsafe path, excluded, kept existing)
    uint64_t bytes = 0; // payload bytes processed
};

struct Progress {
    int entry_index = 0;
    int entry_count = 0;
    uint64_t bytes_done = 0;
    uint64_t bytes_total = 0;
    std::string current;
};

// Return false from a progress callback to cancel the operation.
using ProgressFn = std::function<bool(const Progress&)>;
// Asked when OverwritePolicy::Ask meets an existing file. Must return a
// concrete policy (Overwrite, Skip or Rename).
using OverwriteFn = std::function<OverwritePolicy(const std::string& path, uint64_t size)>;

struct Entry {
    std::string path;
    int64_t size = 0;
    int64_t mtime = 0;
    uint32_t mode = 0;
    bool is_dir = false;
    bool is_symlink = false;
    bool is_encrypted = false;
    std::string symlink;
};

struct ListResult {
    bool ok = true;
    ErrorCode code = ErrorCode::Ok;
    std::string error;
    std::vector<Entry> entries;
    uint64_t total_size = 0;
};

struct CreateOptions {
    Format format = Format::SevenZip;
    int level = 5; // 0 = store, 1..9 = compression level
    bool follow_symlinks = false;
    std::vector<std::string> excludes; // glob patterns against stored paths
    std::string password;              // non-empty => encrypt (ZIP/JAR only)
    bool use_zipcrypto = false;        // legacy weak ZipCrypto instead of AES-256
};

struct ExtractOptions {
    std::string destination;
    OverwritePolicy overwrite = OverwritePolicy::Skip;
    // Glob patterns; a leading '=' means exact literal match. Empty = all.
    std::vector<std::string> include_patterns;
    bool preserve_permissions = true;
    bool preserve_mtime = true;
    bool no_symlinks = false;
    std::string password;           // for encrypted ZIP/JAR archives
    // Safe-extraction limits; 0 means unlimited.
    uint64_t max_entries = 0;       // maximum number of extracted entries
    uint64_t max_total_bytes = 0;   // maximum total uncompressed bytes
    uint64_t max_file_bytes = 0;    // maximum bytes for a single entry
};

struct FormatInfo {
    Format format;
    const char* id;
    const char* description;
    const char* extensions;
    bool can_create;
    bool can_encrypt;
    bool single_file;
};

struct ReadEntryResult {
    bool ok = false;
    ErrorCode code = ErrorCode::General;
    std::string error;
    uint64_t full_size = 0;
    bool truncated = false;
    bool is_symlink = false;
};

// ---- Operations -----------------------------------------------------------

ListResult list(const std::string& archive_path, const ProgressFn& progress = {});
Result extract(const std::string& archive_path, const ExtractOptions& opts,
               const ProgressFn& progress = {}, const OverwriteFn& ask = {});
Result create(const std::string& archive_path, const std::vector<std::string>& inputs,
              const CreateOptions& opts, const ProgressFn& progress = {});
Result test(const std::string& archive_path, const ProgressFn& progress = {},
            const std::string& password = {});

// Reads one entry's decompressed bytes into memory (up to max_bytes; the rest
// is still read so checksums/authentication are verified, and `truncated` is
// set). Used by the GUI preview and hash tools.
ReadEntryResult read_entry(const std::string& archive_path, const std::string& entry_path,
                           std::string& data, uint64_t max_bytes = 64ull * 1024 * 1024,
                           const std::string& password = {});

// Extracts a single entry to a chosen destination file path.
Result extract_entry_to(const std::string& archive_path, const std::string& entry_path,
                        const std::string& dest_file, const std::string& password = {});

// Converts an archive by extracting to a temporary directory and rebuilding it
// in the destination format. create_opts.format/level/password govern output.
Result convert(const std::string& source, const std::string& destination,
               const CreateOptions& create_opts, const ExtractOptions& source_opts = {},
               const ProgressFn& progress = {});

// ---- Helpers --------------------------------------------------------------

const char* format_name(Format f);         // "7z", "zip", "tar.gz", "gz", ...
const char* format_description(Format f);  // "7-Zip archive (.7z)"
const char* format_extension(Format f);    // ".7z", ".tar.gz", ...
bool parse_format(const std::string& text, Format& out);
bool format_from_extension(const std::string& path, Format& out);
bool extension_matches_format(const std::string& path, Format f);
bool is_single_file_format(Format f);
std::vector<Format> all_formats();
std::vector<FormatInfo> format_capabilities();

std::string human_size(uint64_t bytes);
std::string format_time(int64_t t);
std::string mode_string(uint32_t mode);
bool glob_match(const std::string& pattern, const std::string& text);
bool matches_any(const std::vector<std::string>& patterns, const std::string& path);

// True if the file name ends in an extension of a format the reader accepts
// (includes read-only formats such as .rar, .deb, .apk, .docx, ...).
bool has_archive_extension(const std::string& path);

} // namespace freerar
