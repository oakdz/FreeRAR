// FreeRAR — built-in ZIP engine with AES-256 / ZipCrypto encryption
// SPDX-License-Identifier: GPL-3.0-or-later
//
// libarchive can list encrypted ZIP entries but cannot decrypt or encrypt
// them. This module reads the ZIP central directory directly and handles:
//   * AES-128 / AES-192 / AES-256 (WinZip AE-1 and AE-2, method 99)
//   * traditional ZipCrypto (flag bit 0)
//   * store (0) and deflate (8) compression
//   * ZIP64 archives
// Creation writes standard ZIPs encrypted with AES-256 (AE-2) or ZipCrypto.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace freerar::zipengine {

enum class Status { Ok, BadPassword, Corrupt, Unsupported, IoError, Cancelled };

struct Entry {
    std::string name;          // UTF-8, '/' separators
    uint16_t flags = 0;
    uint16_t method = 0;       // actual compression method (AES resolved)
    uint16_t dos_time = 0;
    uint16_t dos_date = 0;
    uint32_t crc = 0;
    uint64_t comp_size = 0;    // includes encryption overhead
    uint64_t uncomp_size = 0;
    uint64_t local_offset = 0;
    uint32_t external_attrs = 0;
    uint16_t version_made = 0;
    uint16_t version_needed = 0;
    bool encrypted = false;
    bool aes = false;
    int aes_strength = 0;      // 1 = AES-128, 2 = AES-192, 3 = AES-256
    int aes_version = 0;       // 1 = AE-1, 2 = AE-2
    bool zip64 = false;

    bool is_dir() const;
    bool is_symlink() const;
    uint32_t unix_mode() const;
};

bool looks_like_zip(const std::string& path);

// Parses the central directory. Returns Status::Unsupported if the file is not
// a ZIP archive.
Status read_directory(const std::string& archive_path, std::vector<Entry>& out, std::string& error);

// Streams the decompressed bytes of one entry to sink (return false to cancel).
// For encrypted entries password must be supplied; wrong password yields
// Status::BadPassword. Corrupt data / failed authentication yields
// Status::Corrupt.
Status extract_entry(const std::string& archive_path, const Entry& entry, const std::string& password,
                     const std::function<bool(const char*, size_t)>& sink, std::string& error);

// ---- Creation --------------------------------------------------------------

enum class Crypto { None, Aes256, ZipCrypto };

struct CreateItem {
    std::string name;         // stored name with '/' separators; directories end in '/'
    std::string source;       // filesystem path; unused for synthetic/dirs/symlinks
    bool is_dir = false;
    bool is_symlink = false;
    std::string link_target;  // symlink target text
    bool synthetic = false;   // use in-memory `data` as content
    std::string data;
    uint32_t mode = 0644;
    int64_t mtime = 0;        // unix seconds
    uint64_t size = 0;        // expected payload size (for progress)
};

struct CreateParams {
    Crypto crypto = Crypto::None;
    std::string password;
    int level = 5;
    std::string tmp_path;     // temp output file written by this function
};

// progress(done_bytes, total_bytes, current_name) -> false to cancel
using CreateProgress = std::function<bool(uint64_t, uint64_t, const std::string&)>;

Status create_zip(const CreateParams& params, const std::vector<CreateItem>& items,
                  const CreateProgress& progress, std::string& error);

int64_t dos_to_unix(uint16_t dos_date, uint16_t dos_time);
void unix_to_dos(int64_t unix_time, uint16_t& dos_date, uint16_t& dos_time);

// Exposed for unit tests / other modules.
bool aes_self_test();

} // namespace freerar::zipengine
