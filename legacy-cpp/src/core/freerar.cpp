// FreeRAR — cross-platform archive engine (implementation)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "freerar.h"
#include "zip_engine.h"

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <system_error>

namespace fs = std::filesystem;

namespace freerar {
namespace {

constexpr size_t kChunk = 64 * 1024;

struct ReadGuard {
    archive* a = nullptr;
    explicit ReadGuard(archive* p) : a(p) {}
    ~ReadGuard() { if (a) archive_read_free(a); }
    ReadGuard(const ReadGuard&) = delete;
    ReadGuard& operator=(const ReadGuard&) = delete;
};

struct WriteGuard {
    archive* a = nullptr;
    explicit WriteGuard(archive* p) : a(p) {}
    ~WriteGuard() { if (a) archive_write_free(a); }
    WriteGuard(const WriteGuard&) = delete;
    WriteGuard& operator=(const WriteGuard&) = delete;
};

std::string aerr(archive* a, const char* fallback) {
    const char* s = archive_error_string(a);
    return (s && *s) ? std::string(s) : std::string(fallback);
}

fs::path fs_from_utf8(const std::string& s) {
#if defined(__cpp_char8_t)
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
#else
    return fs::u8path(s);
#endif
}

std::string fs_to_utf8(const fs::path& p) {
    auto u8 = p.generic_u8string();
#if defined(__cpp_char8_t)
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
#else
    return u8;
#endif
}

// ---- platform-tuned libarchive open helpers --------------------------------

bool looks_like_compressed_stream(const std::string& path);

std::string open_reader(archive* a, const std::string& path) {
    archive_read_support_filter_all(a);
    const bool compressed_stream = looks_like_compressed_stream(path);
    Format ext_fmt;
    const bool ext_known = format_from_extension(path, ext_fmt);
    if (compressed_stream && (!ext_known || is_single_file_format(ext_fmt))) {
        // Single-file compressed data: read it as raw so that text payloads are
        // not misdetected as mtree or another text-based format.
        archive_read_support_format_raw(a);
    } else {
        archive_read_support_format_all(a);
        if (compressed_stream) archive_read_support_format_raw(a);
    }
    int r;
#ifdef _WIN32
    r = archive_read_open_filename_w(a, fs_from_utf8(path).wstring().c_str(), 102400);
#else
    r = archive_read_open_filename(a, path.c_str(), 102400);
#endif
    if (r != ARCHIVE_OK) return aerr(a, "cannot open archive");
    return {};
}

std::string open_writer(archive* a, const std::string& path) {
    int r;
#ifdef _WIN32
    r = archive_write_open_filename_w(a, fs_from_utf8(path).wstring().c_str());
#else
    r = archive_write_open_filename(a, path.c_str());
#endif
    if (r != ARCHIVE_OK) return aerr(a, "cannot open output file");
    return {};
}

// ---- path safety -----------------------------------------------------------

// Normalise an archive member name into a relative path that cannot escape the
// extraction directory. Returns false for absolute, drive-qualified, or ".."
// containing names (and for empty results such as "./").
bool sanitize_entry_path(const std::string& raw, std::string& clean) {
    std::string s = raw;
    for (char& c : s) {
        if (c == '\\') c = '/';
    }
    if (s.size() >= 2 && std::isalpha(static_cast<unsigned char>(s[0])) && s[1] == ':') {
        s.erase(0, 2);
    }
    std::vector<std::string> parts;
    size_t i = 0;
    while (i <= s.size()) {
        size_t j = s.find('/', i);
        if (j == std::string::npos) j = s.size();
        std::string part = s.substr(i, j - i);
        if (part.empty() || part == ".") {
            // skip
        } else if (part == "..") {
            return false;
        } else if (part.find('\0') != std::string::npos || part.find(':') != std::string::npos) {
            return false;
        } else {
            parts.push_back(std::move(part));
        }
        i = j + 1;
    }
    if (parts.empty()) return false;
    clean.clear();
    for (size_t k = 0; k < parts.size(); ++k) {
        if (k) clean += '/';
        clean += parts[k];
    }
    return true;
}

bool symlink_stays_inside(const std::string& clean_link_path, const std::string& link_target) {
    if (link_target.empty()) return false;
    std::string t = link_target;
    for (char& c : t) {
        if (c == '\\') c = '/';
    }
    if (t[0] == '/') return false;
    if (t.size() >= 2 && std::isalpha(static_cast<unsigned char>(t[0])) && t[1] == ':') return false;
    fs::path combined = fs_from_utf8(clean_link_path).parent_path() / fs_from_utf8(t);
    fs::path norm = combined.lexically_normal();
    auto it = norm.begin();
    if (it == norm.end()) return false;
    return *it != "..";
}

std::string unique_name_utf8(const fs::path& target) {
    fs::path dir = target.parent_path();
    fs::path stem = target.stem();
    fs::path ext = target.extension();
    std::string dir_s = fs_to_utf8(dir);
    std::string stem_s = fs_to_utf8(stem);
    std::string ext_s = fs_to_utf8(ext);
    if (!stem_s.empty() && stem_s.back() == '/') stem_s.pop_back();
    for (int n = 1; n < 100000; ++n) {
        std::string cand_name = stem_s + " (" + std::to_string(n) + ")" + ext_s;
        std::string full = dir_s.empty() ? cand_name : dir_s + "/" + cand_name;
        fs::path cand = fs_from_utf8(full);
        std::error_code ec;
        fs::file_status st = fs::symlink_status(cand, ec);
        if (!fs::exists(st) && !fs::is_symlink(st)) return full;
    }
    return fs_to_utf8(target);
}

fs::path unique_archive_member_name(const std::string& name, const std::set<std::string>& seen) {
    if (!seen.count(name)) return fs_from_utf8(name);
    size_t slash = name.find_last_of('/');
    std::string dir = slash == std::string::npos ? "" : name.substr(0, slash + 1);
    std::string base = slash == std::string::npos ? name : name.substr(slash + 1);
    std::string stem = base, ext;
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos && dot != 0) {
        stem = base.substr(0, dot);
        ext = base.substr(dot);
    }
    for (int n = 1; n < 100000; ++n) {
        std::string cand = dir + stem + " (" + std::to_string(n) + ")" + ext;
        if (!seen.count(cand)) return fs_from_utf8(cand);
    }
    return fs_from_utf8(name);
}

// ---- metadata conversion ---------------------------------------------------

uint32_t perms_to_unix(fs::perms p) {
    uint32_t m = 0;
    auto has = [&](fs::perms bit) { return (p & bit) != fs::perms::none; };
    if (has(fs::perms::owner_read)) m |= 0400;
    if (has(fs::perms::owner_write)) m |= 0200;
    if (has(fs::perms::owner_exec)) m |= 0100;
    if (has(fs::perms::group_read)) m |= 0040;
    if (has(fs::perms::group_write)) m |= 0020;
    if (has(fs::perms::group_exec)) m |= 0010;
    if (has(fs::perms::others_read)) m |= 0004;
    if (has(fs::perms::others_write)) m |= 0002;
    if (has(fs::perms::others_exec)) m |= 0001;
    return m;
}

int64_t filetime_to_time_t(fs::file_time_type ft) {
    auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        ft - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    return static_cast<int64_t>(std::chrono::system_clock::to_time_t(sys));
}

fs::file_time_type time_t_to_filetime(int64_t t) {
    auto sys = std::chrono::system_clock::from_time_t(static_cast<std::time_t>(t));
    auto delta = sys.time_since_epoch() - std::chrono::system_clock::now().time_since_epoch();
    return fs::file_time_type::clock::now() + std::chrono::duration_cast<fs::file_time_type::duration>(delta);
}

void apply_metadata(const fs::path& target, uint32_t mode, int64_t mtime, bool perms, bool times) {
    std::error_code ec;
    if (times) {
        fs::last_write_time(target, time_t_to_filetime(mtime), ec);
    }
    if (perms) {
        uint32_t bits = mode & 0777;
        if (bits != 0) {
#if defined(_WIN32)
            // Windows only models the read-only bit; apply read-only when no
            // write bit is set, otherwise clear it.
            fs::permissions(target, (bits & 0222) ? fs::perms::owner_write : fs::perms::owner_read,
                            fs::perm_options::replace, ec);
#else
            fs::permissions(target, static_cast<fs::perms>(bits), fs::perm_options::replace, ec);
#endif
        }
    }
}


// True when the file starts with a single-file compression stream magic; only
// then is libarchive's raw reader enabled (so corrupt archives are still
// reported as errors instead of being treated as raw data).
bool looks_like_compressed_stream(const std::string& path) {
    std::ifstream f(fs_from_utf8(path), std::ios::binary);
    if (!f) return false;
    unsigned char s[6] = {0, 0, 0, 0, 0, 0};
    f.read(reinterpret_cast<char*>(s), 6);
    std::streamsize n = f.gcount();
    if (n >= 2 && s[0] == 0x1F && s[1] == 0x8B) return true; // gzip
    if (n >= 3 && s[0] == 'B' && s[1] == 'Z' && s[2] == 'h') return true; // bzip2
    if (n >= 6 && s[0] == 0xFD && s[1] == 0x37 && s[2] == 0x7A && s[3] == 0x58 && s[4] == 0x5A && s[5] == 0x00) return true; // xz
    if (n >= 4 && s[0] == 0x28 && s[1] == 0xB5 && s[2] == 0x2F && s[3] == 0xFD) return true; // zstd
    if (n >= 4 && s[0] == 0x04 && s[1] == 0x22 && s[2] == 0x4D && s[3] == 0x18) return true; // lz4 frame
    if (n >= 2 && s[0] == 0x1F && s[1] == 0x9D) return true; // compress
    if (n >= 3 && s[0] == 0x5D && s[1] == 0x00 && s[2] == 0x00) return true; // lzma alone
    return false;
}

// Destination name derived from a single-file compressed archive name:
// "notes.txt.gz" -> "notes.txt", "dump.zst" -> "dump".
std::string derived_single_name(const std::string& archive_path) {
    fs::path p = fs_from_utf8(archive_path);
    std::string base = fs_to_utf8(p.filename());
    std::string lower;
    for (char c : base) lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static const char* exts[] = {".gzip", ".bzip2", ".lz4", ".lzma", ".zstd", ".bz2", ".zst", ".xz", ".gz", ".lz", ".z"};
    for (const char* e : exts) {
        size_t n = std::strlen(e);
        if (lower.size() > n && lower.compare(lower.size() - n, n, e) == 0) {
            return base.substr(0, base.size() - n);
        }
    }
    return base + ".out";
}

ErrorCode classify_error_text(const std::string& msg) {
    std::string lower;
    for (char c : msg) lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower.find("passphrase") != std::string::npos || lower.find("encrypt") != std::string::npos ||
        lower.find("password") != std::string::npos) {
        return ErrorCode::BadPassword;
    }
    if (lower.find("unrecognized archive") != std::string::npos ||
        lower.find("unsupported") != std::string::npos ||
        lower.find("not supported") != std::string::npos ||
        lower.find("cannot guess") != std::string::npos) {
        return ErrorCode::Unsupported;
    }
    if (lower.find("no such file") != std::string::npos || lower.find("failed to open") != std::string::npos ||
        lower.find("can't open") != std::string::npos || lower.find("cannot open") != std::string::npos ||
        lower.find("permission denied") != std::string::npos) {
        return ErrorCode::General;
    }
    return ErrorCode::Corrupt;
}

Result make_fail(ErrorCode code, const std::string& msg) {
    Result r;
    r.ok = false;
    r.code = code;
    r.error = msg;
    return r;
}

ErrorCode zip_status_code(zipengine::Status st) {
    switch (st) {
        case zipengine::Status::Ok: return ErrorCode::Ok;
        case zipengine::Status::BadPassword: return ErrorCode::BadPassword;
        case zipengine::Status::Corrupt: return ErrorCode::Corrupt;
        case zipengine::Status::Unsupported: return ErrorCode::Unsupported;
        case zipengine::Status::Cancelled: return ErrorCode::General;
        case zipengine::Status::IoError: return ErrorCode::General;
    }
    return ErrorCode::General;
}

std::string lower_ascii(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in) out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool ends_with(const std::string& s, const char* suffix) {
    size_t n = std::strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

// ---- create-side collection ------------------------------------------------

struct Item {
    fs::path path;
    std::string name;
    bool is_dir = false;
    bool is_symlink = false;
    bool is_reg = false;
    bool synthetic = false; // in-memory content (e.g. JAR manifest)
    std::string data;
};

void collect_item(const fs::path& p, const std::string& name, const CreateOptions& opts,
                  std::vector<Item>& items, std::vector<std::string>& errors) {
    if (!opts.excludes.empty() && matches_any(opts.excludes, name)) return;
    std::error_code ec;
    fs::file_status st = fs::symlink_status(p, ec);
    if (ec || !fs::exists(st)) {
        errors.push_back("cannot stat: " + fs_to_utf8(p));
        return;
    }
    if (fs::is_symlink(st) && !opts.follow_symlinks) {
        Item it;
        it.path = p;
        it.name = name;
        it.is_symlink = true;
        items.push_back(std::move(it));
        return;
    }
    if (opts.follow_symlinks) st = fs::status(p, ec);
    if (fs::is_directory(st)) {
        Item dit;
        dit.path = p;
        dit.name = name;
        dit.is_dir = true;
        items.push_back(std::move(dit));
        std::error_code itec;
        fs::directory_iterator it(p, fs::directory_options::skip_permission_denied, itec);
        if (itec) {
            errors.push_back("cannot read directory: " + fs_to_utf8(p));
            return;
        }
        std::vector<fs::path> kids;
        for (const auto& de : it) kids.push_back(de.path());
        std::sort(kids.begin(), kids.end());
        for (const auto& k : kids) {
            collect_item(k, name + "/" + fs_to_utf8(k.filename()), opts, items, errors);
        }
    } else if (fs::is_regular_file(st)) {
        Item rit;
        rit.path = p;
        rit.name = name;
        rit.is_reg = true;
        items.push_back(std::move(rit));
    }
    // fifos, sockets, devices are not archived
}

} // namespace

// ---- public: formats -------------------------------------------------------

const char* format_name(Format f) {
    switch (f) {
        case Format::SevenZip: return "7z";
        case Format::Zip: return "zip";
        case Format::Jar: return "jar";
        case Format::Tar: return "tar";
        case Format::TarGz: return "tar.gz";
        case Format::TarXz: return "tar.xz";
        case Format::TarBz2: return "tar.bz2";
        case Format::TarZst: return "tar.zst";
        case Format::TarLz4: return "tar.lz4";
        case Format::Gz: return "gz";
        case Format::Bz2: return "bz2";
        case Format::Xz: return "xz";
        case Format::Zst: return "zst";
        case Format::Lz4: return "lz4";
        case Format::Cpio: return "cpio";
        case Format::Ar: return "ar";
        case Format::Iso: return "iso";
        case Format::Xar: return "xar";
    }
    return "7z";
}

const char* format_description(Format f) {
    switch (f) {
        case Format::SevenZip: return "7-Zip archive (.7z)";
        case Format::Zip: return "ZIP archive (.zip)";
        case Format::Jar: return "Java archive (.jar)";
        case Format::Tar: return "Tar archive (.tar)";
        case Format::TarGz: return "Gzip-compressed tar (.tar.gz)";
        case Format::TarXz: return "XZ-compressed tar (.tar.xz)";
        case Format::TarBz2: return "Bzip2-compressed tar (.tar.bz2)";
        case Format::TarZst: return "Zstandard-compressed tar (.tar.zst)";
        case Format::TarLz4: return "LZ4-compressed tar (.tar.lz4)";
        case Format::Gz: return "Gzip-compressed file (.gz)";
        case Format::Bz2: return "Bzip2-compressed file (.bz2)";
        case Format::Xz: return "XZ-compressed file (.xz)";
        case Format::Zst: return "Zstandard-compressed file (.zst)";
        case Format::Lz4: return "LZ4-compressed file (.lz4)";
        case Format::Cpio: return "Cpio archive (.cpio)";
        case Format::Ar: return "Unix ar archive (.ar)";
        case Format::Iso: return "ISO 9660 disc image (.iso)";
        case Format::Xar: return "XAR archive (.xar)";
    }
    return "";
}

const char* format_extension(Format f) {
    switch (f) {
        case Format::SevenZip: return ".7z";
        case Format::Zip: return ".zip";
        case Format::Jar: return ".jar";
        case Format::Tar: return ".tar";
        case Format::TarGz: return ".tar.gz";
        case Format::TarXz: return ".tar.xz";
        case Format::TarBz2: return ".tar.bz2";
        case Format::TarZst: return ".tar.zst";
        case Format::TarLz4: return ".tar.lz4";
        case Format::Gz: return ".gz";
        case Format::Bz2: return ".bz2";
        case Format::Xz: return ".xz";
        case Format::Zst: return ".zst";
        case Format::Lz4: return ".lz4";
        case Format::Cpio: return ".cpio";
        case Format::Ar: return ".ar";
        case Format::Iso: return ".iso";
        case Format::Xar: return ".xar";
    }
    return ".7z";
}

bool is_single_file_format(Format f) {
    switch (f) {
        case Format::Gz:
        case Format::Bz2:
        case Format::Xz:
        case Format::Zst:
        case Format::Lz4:
            return true;
        default:
            return false;
    }
}

std::vector<Format> all_formats() {
    return {Format::SevenZip, Format::Zip, Format::Jar, Format::Tar, Format::TarGz,
            Format::TarXz, Format::TarBz2, Format::TarZst, Format::TarLz4,
            Format::Gz, Format::Bz2, Format::Xz, Format::Zst, Format::Lz4,
            Format::Cpio, Format::Ar, Format::Iso, Format::Xar};
}

std::vector<FormatInfo> format_capabilities() {
    std::vector<FormatInfo> out;
    for (Format f : all_formats()) {
        bool enc = (f == Format::Zip || f == Format::Jar);
        out.push_back(FormatInfo{f, format_name(f), format_description(f), format_extension(f),
                                 true, enc, is_single_file_format(f)});
    }
    return out;
}

bool parse_format(const std::string& text, Format& out) {
    std::string s = lower_ascii(text);
    if (s == "7z" || s == "7zip" || s == "7-zip") { out = Format::SevenZip; return true; }
    if (s == "zip") { out = Format::Zip; return true; }
    if (s == "jar") { out = Format::Jar; return true; }
    if (s == "tar") { out = Format::Tar; return true; }
    if (s == "tar.gz" || s == "tgz" || s == "targz") { out = Format::TarGz; return true; }
    if (s == "tar.xz" || s == "txz" || s == "tarxz") { out = Format::TarXz; return true; }
    if (s == "tar.bz2" || s == "tbz2" || s == "tbz" || s == "tarbz2") { out = Format::TarBz2; return true; }
    if (s == "tar.zst" || s == "tzst" || s == "tarzst" || s == "tar.zstd") { out = Format::TarZst; return true; }
    if (s == "tar.lz4" || s == "tarlz4") { out = Format::TarLz4; return true; }
    if (s == "gz" || s == "gzip") { out = Format::Gz; return true; }
    if (s == "bz2" || s == "bzip2") { out = Format::Bz2; return true; }
    if (s == "xz") { out = Format::Xz; return true; }
    if (s == "zst" || s == "zstd") { out = Format::Zst; return true; }
    if (s == "lz4") { out = Format::Lz4; return true; }
    if (s == "cpio") { out = Format::Cpio; return true; }
    if (s == "ar") { out = Format::Ar; return true; }
    if (s == "iso" || s == "iso9660") { out = Format::Iso; return true; }
    if (s == "xar") { out = Format::Xar; return true; }
    return false;
}

bool format_from_extension(const std::string& path, Format& out) {
    std::string s = lower_ascii(path);
    if (ends_with(s, ".tar.gz") || ends_with(s, ".tgz")) { out = Format::TarGz; return true; }
    if (ends_with(s, ".tar.xz") || ends_with(s, ".txz")) { out = Format::TarXz; return true; }
    if (ends_with(s, ".tar.bz2") || ends_with(s, ".tbz2") || ends_with(s, ".tbz")) { out = Format::TarBz2; return true; }
    if (ends_with(s, ".tar.zst") || ends_with(s, ".tzst")) { out = Format::TarZst; return true; }
    if (ends_with(s, ".tar.lz4")) { out = Format::TarLz4; return true; }
    if (ends_with(s, ".tar")) { out = Format::Tar; return true; }
    if (ends_with(s, ".7z")) { out = Format::SevenZip; return true; }
    if (ends_with(s, ".jar")) { out = Format::Jar; return true; }
    if (ends_with(s, ".zip")) { out = Format::Zip; return true; }
    if (ends_with(s, ".cpio")) { out = Format::Cpio; return true; }
    if (ends_with(s, ".ar")) { out = Format::Ar; return true; }
    if (ends_with(s, ".iso")) { out = Format::Iso; return true; }
    if (ends_with(s, ".xar")) { out = Format::Xar; return true; }
    if (ends_with(s, ".gz") || ends_with(s, ".gzip")) { out = Format::Gz; return true; }
    if (ends_with(s, ".bz2") || ends_with(s, ".bzip2")) { out = Format::Bz2; return true; }
    if (ends_with(s, ".xz")) { out = Format::Xz; return true; }
    if (ends_with(s, ".zst") || ends_with(s, ".zstd")) { out = Format::Zst; return true; }
    if (ends_with(s, ".lz4")) { out = Format::Lz4; return true; }
    return false;
}

bool extension_matches_format(const std::string& path, Format f) {
    Format detected;
    return format_from_extension(path, detected) && detected == f;
}

bool has_archive_extension(const std::string& path) {
    Format f;
    if (format_from_extension(path, f)) return true;
    std::string s = lower_ascii(path);
    static const char* read_only[] = {
        ".rar", ".r00", ".cab", ".lha", ".lzh", ".war", ".ear", ".apk", ".ipa", ".epub",
        ".odt", ".ods", ".odp", ".docx", ".xlsx", ".pptx", ".deb", ".rpm", ".mtree",
        ".warc", ".lzma", ".lzip", ".lz", ".z", ".jar", ".zipx", ".001",
    };
    for (const char* e : read_only) {
        if (ends_with(s, e)) return true;
    }
    return false;
}

// ---- public: helpers -------------------------------------------------------

std::string human_size(uint64_t bytes) {
    static const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
    double v = static_cast<double>(bytes);
    size_t u = 0;
    while (v >= 1024.0 && u < 5) {
        v /= 1024.0;
        ++u;
    }
    char buf[64];
    if (u == 0) {
        std::snprintf(buf, sizeof buf, "%llu B", static_cast<unsigned long long>(bytes));
    } else {
        std::snprintf(buf, sizeof buf, "%.1f %s", v, units[u]);
    }
    return buf;
}

std::string format_time(int64_t t) {
    if (t <= 0) return "-";
    std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &tm);
    return buf;
}

std::string mode_string(uint32_t mode) {
    std::string s(10, '-');
    uint32_t ft = mode & 0170000;
    if (ft == 0040000) s[0] = 'd';
    else if (ft == 0120000) s[0] = 'l';
    else if (ft == 0020000) s[0] = 'c';
    else if (ft == 0060000) s[0] = 'b';
    else if (ft == 0010000) s[0] = 'p';
    else if (ft == 0140000) s[0] = 's';
    const char* rwx = "rwxrwxrwx";
    for (int i = 0; i < 9; ++i) {
        if (mode & (1u << (8 - i))) s[static_cast<size_t>(i + 1)] = rwx[i];
    }
    if (mode & 04000) s[3] = (s[3] == 'x') ? 's' : 'S';
    if (mode & 02000) s[6] = (s[6] == 'x') ? 's' : 'S';
    if (mode & 01000) s[9] = (s[9] == 'x') ? 't' : 'T';
    return s;
}

bool glob_match(const std::string& p, const std::string& t) {
    size_t pi = 0, ti = 0;
    size_t star = std::string::npos, mark = 0;
    while (ti < t.size()) {
        if (pi < p.size() && (p[pi] == '?' || p[pi] == t[ti])) {
            ++pi;
            ++ti;
        } else if (pi < p.size() && p[pi] == '*') {
            star = pi++;
            mark = ti;
        } else if (star != std::string::npos) {
            pi = star + 1;
            ti = ++mark;
        } else {
            return false;
        }
    }
    while (pi < p.size() && p[pi] == '*') ++pi;
    return pi == p.size();
}

bool matches_any(const std::vector<std::string>& patterns, const std::string& path) {
    if (patterns.empty()) return true;
    std::string clean = path;
    while (!clean.empty() && clean.back() == '/') clean.pop_back();
    size_t slash = clean.find_last_of('/');
    std::string base = slash == std::string::npos ? clean : clean.substr(slash + 1);
    for (const auto& raw : patterns) {
        if (raw.empty()) continue;
        if (raw[0] == '=') {
            const std::string lit = raw.substr(1);
            if (clean == lit) return true;
            // A literal folder path selects its children too.
            if (clean.size() > lit.size() && clean.compare(0, lit.size(), lit) == 0 &&
                clean[lit.size()] == '/') {
                return true;
            }
            continue;
        }
        if (glob_match(raw, clean) || glob_match(raw, base)) return true;
        std::string pref = raw;
        while (!pref.empty() && pref.back() == '/') pref.pop_back();
        if (!pref.empty() && clean.size() > pref.size() && clean.compare(0, pref.size(), pref) == 0 &&
            clean[pref.size()] == '/') {
            return true;
        }
        if (!pref.empty() && glob_match(pref + "/*", clean)) return true;
    }
    return false;
}

// ---- public: list ----------------------------------------------------------

ListResult list(const std::string& archive_path, const ProgressFn& progress) {
    ListResult out;
    // ZIP archives (including AES/ZipCrypto encrypted ones) are listed with the
    // built-in engine so encrypted headers never trip up libarchive.
    if (zipengine::looks_like_zip(archive_path)) {
        std::vector<zipengine::Entry> zes;
        std::string zerr;
        zipengine::Status zst = zipengine::read_directory(archive_path, zes, zerr);
        if (zst == zipengine::Status::Ok) {
            int idx = 0;
            for (const auto& ze : zes) {
                Entry en;
                en.path = ze.name;
                en.size = static_cast<int64_t>(ze.uncomp_size);
                en.mtime = zipengine::dos_to_unix(ze.dos_date, ze.dos_time);
                uint32_t mode = ze.unix_mode();
                if (mode == 0) {
                    if (ze.is_dir()) mode = 0040755u;
                    else if (ze.is_symlink()) mode = 0120777u;
                    else mode = 0100644u;
                }
                en.mode = mode;
                en.is_dir = ze.is_dir();
                en.is_symlink = ze.is_symlink();
                en.is_encrypted = ze.encrypted;
                out.total_size += ze.uncomp_size;
                out.entries.push_back(std::move(en));
                ++idx;
                if (progress) {
                    const Entry& last = out.entries.back();
                    Progress pr;
                    pr.entry_index = idx;
                    pr.bytes_done = static_cast<uint64_t>(last.size);
                    pr.bytes_total = out.total_size;
                    pr.current = last.path;
                    if (!progress(pr)) {
                        out.ok = false;
                        out.code = ErrorCode::General;
                        out.error = "Cancelled";
                        return out;
                    }
                }
            }
            return out;
        }
        if (zst != zipengine::Status::Unsupported) {
            out.ok = false;
            out.code = zip_status_code(zst);
            out.error = zerr.empty() ? "cannot read ZIP directory" : zerr;
            return out;
        }
    }
    archive* a = archive_read_new();
    ReadGuard guard(a);
    if (!a) {
        out.ok = false;
        out.code = ErrorCode::General;
        out.error = "out of memory";
        return out;
    }
    std::string err = open_reader(a, archive_path);
    if (!err.empty()) {
        out.ok = false;
        out.code = classify_error_text(err);
        out.error = err;
        return out;
    }
    archive_entry* e = nullptr;
    int idx = 0;
    std::string raw_name = derived_single_name(archive_path);
    bool raw_bid = false;
    while (true) {
        int r = archive_read_next_header(a, &e);
        if (r == ARCHIVE_EOF) break;
        if (r < ARCHIVE_WARN) {
            out.ok = false;
            std::string msg = aerr(a, "corrupt or unsupported archive");
            out.code = classify_error_text(msg);
            out.error = msg;
            return out;
        }
        raw_bid = (archive_format(a) == ARCHIVE_FORMAT_RAW);
        Entry en;
        const char* p = archive_entry_pathname_utf8(e);
        if (!p) p = archive_entry_pathname(e);
        en.path = p ? p : "";
        if (raw_bid && (en.path.empty() || en.path == "data")) en.path = raw_name;
        en.size = archive_entry_size_is_set(e) ? static_cast<int64_t>(archive_entry_size(e)) : 0;
        if (en.size < 0) en.size = 0;
        en.mtime = archive_entry_mtime_is_set(e) ? static_cast<int64_t>(archive_entry_mtime(e)) : 0;
        en.mode = static_cast<uint32_t>(archive_entry_mode(e));
        auto ft = archive_entry_filetype(e);
        en.is_dir = (ft == AE_IFDIR);
        en.is_symlink = (ft == AE_IFLNK);
        en.is_encrypted = archive_entry_is_encrypted(e) != 0;
        const char* sl = archive_entry_symlink_utf8(e);
        if (!sl) sl = archive_entry_symlink(e);
        if (sl) en.symlink = sl;
        out.total_size += static_cast<uint64_t>(en.size);
        out.entries.push_back(std::move(en));
        ++idx;
        if (progress) {
            const Entry& last = out.entries.back();
            Progress pr;
            pr.entry_index = idx;
            pr.bytes_done = static_cast<uint64_t>(last.size);
            pr.bytes_total = out.total_size;
            pr.current = last.path;
            if (!progress(pr)) {
                out.ok = false;
                out.code = ErrorCode::General;
                out.error = "Cancelled";
                return out;
            }
        }
    }
    if (out.entries.empty()) {
        out.ok = false;
        out.code = ErrorCode::Unsupported;
        out.error = "Unrecognized archive format (empty or not an archive)";
        return out;
    }
    return out;
}

// ---- zip extraction (encrypted ZIP/JAR via the built-in engine) -------------

namespace {

Result extract_zip_custom(const std::string& archive_path, const ExtractOptions& opts,
                          const fs::path& dest, const ListResult& pre,
                          const ProgressFn& progress, const OverwriteFn& ask) {
    Result res;
    std::vector<zipengine::Entry> entries;
    std::string err;
    zipengine::Status st = zipengine::read_directory(archive_path, entries, err);
    if (st != zipengine::Status::Ok) {
        res.ok = false;
        res.code = zip_status_code(st);
        res.error = err.empty() ? "cannot read ZIP directory" : err;
        return res;
    }

    uint64_t total_bytes = 0;
    int total_entries = static_cast<int>(entries.size());
    for (const auto& ze : entries) {
        if (!ze.is_dir()) total_bytes += ze.uncomp_size;
    }
    (void)pre;

    struct DeferredZipDir {
        fs::path path;
        uint32_t mode;
        int64_t mtime;
    };
    std::vector<DeferredZipDir> dirs;

    auto policy_for = [&](const fs::path& target, uint64_t size) {
        if (opts.overwrite != OverwritePolicy::Ask) return opts.overwrite;
        if (ask) {
            OverwritePolicy p = ask(fs_to_utf8(target), size);
            if (p != OverwritePolicy::Ask) return p;
        }
        return OverwritePolicy::Skip;
    };
    auto prepare_target = [&](fs::path& target, uint64_t size) -> bool {
        std::error_code sec;
        fs::file_status fst = fs::symlink_status(target, sec);
        bool exists = fs::exists(fst) || fs::is_symlink(fst);
        if (!exists) return true;
        OverwritePolicy p = policy_for(target, size);
        if (p == OverwritePolicy::Skip) return false;
        if (p == OverwritePolicy::Rename) {
            target = fs_from_utf8(unique_name_utf8(target));
            return true;
        }
        std::error_code rec;
        fs::remove_all(target, rec);
        return true;
    };

    uint64_t bytes_done = 0;
    int idx = 0;
    auto emit = [&](const std::string& name) -> bool {
        if (!progress) return true;
        Progress pr;
        pr.entry_index = idx;
        pr.entry_count = total_entries;
        pr.bytes_done = bytes_done;
        pr.bytes_total = std::max(total_bytes, bytes_done);
        pr.current = name;
        return progress(pr);
    };

    for (const auto& ze : entries) {
        std::string clean;
        if (!sanitize_entry_path(ze.name, clean)) {
            res.skipped++;
            continue;
        }
        if (!matches_any(opts.include_patterns, clean)) continue;

        if (opts.max_entries > 0 && static_cast<uint64_t>(res.entries) >= opts.max_entries) {
            res.ok = false;
            res.code = ErrorCode::Blocked;
            res.error = "Extraction blocked: entry limit reached (" + std::to_string(opts.max_entries) + ")";
            return res;
        }

        fs::path target = dest / fs_from_utf8(clean);
        int64_t mtime = zipengine::dos_to_unix(ze.dos_date, ze.dos_time);
        uint32_t mode = ze.unix_mode();
        bool is_dir = ze.is_dir();

        if (is_dir) {
            std::error_code dec;
            fs::create_directories(target, dec);
            if (dec) {
                res.ok = false;
                res.code = ErrorCode::General;
                res.error = "cannot create directory: " + fs_to_utf8(target) + ": " + dec.message();
                return res;
            }
            dirs.push_back(DeferredZipDir{target, mode, mtime});
            res.entries++;
            ++idx;
            if (!emit(clean)) {
                res.ok = false;
                res.cancelled = true;
                res.error = "Cancelled";
                return res;
            }
            continue;
        }

        if (opts.max_file_bytes > 0 && ze.uncomp_size > opts.max_file_bytes) {
            res.ok = false;
            res.code = ErrorCode::Blocked;
            res.error = "Extraction blocked: " + clean + " exceeds the single-file size limit";
            return res;
        }
        if (opts.max_total_bytes > 0 && res.bytes + ze.uncomp_size > opts.max_total_bytes) {
            res.ok = false;
            res.code = ErrorCode::Blocked;
            res.error = "Extraction blocked: total extracted size limit reached";
            return res;
        }

        if (ze.is_symlink()) {
            if (opts.no_symlinks) {
                res.skipped++;
                continue;
            }
            std::string link_target;
            std::string eerr;
            auto sink = [&](const char* d, size_t n) -> bool {
                if (link_target.size() + n > 4096) return false;
                link_target.append(d, n);
                return true;
            };
            zipengine::Status st2 = zipengine::extract_entry(archive_path, ze, opts.password, sink, eerr);
            if (st2 != zipengine::Status::Ok) {
                if (st2 == zipengine::Status::Cancelled) {
                    res.skipped++;
                    continue; // oversized symlink payload: skip
                }
                res.ok = false;
                if (st2 == zipengine::Status::BadPassword && eerr.empty()) eerr = "Password required or wrong password";
                res.code = zip_status_code(st2);
                res.error = eerr;
                return res;
            }
            if (!symlink_stays_inside(clean, link_target)) {
                res.skipped++;
                continue;
            }
            std::error_code dec;
            fs::create_directories(target.parent_path(), dec);
            if (!prepare_target(target, 0)) {
                res.skipped++;
                continue;
            }
            std::error_code lec;
            fs::create_symlink(fs_from_utf8(link_target), target, lec);
            if (lec) {
                res.skipped++;
                continue;
            }
            res.entries++;
            ++idx;
            if (!emit(clean)) {
                res.ok = false;
                res.cancelled = true;
                res.error = "Cancelled";
                return res;
            }
            continue;
        }

        std::error_code dec;
        fs::create_directories(target.parent_path(), dec);
        if (dec) {
            res.ok = false;
            res.code = ErrorCode::General;
            res.error = "cannot create directory for " + clean + ": " + dec.message();
            return res;
        }
        if (!prepare_target(target, ze.uncomp_size)) {
            res.skipped++;
            continue;
        }
        std::ofstream ofs(target, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            res.ok = false;
            res.code = ErrorCode::General;
            res.error = "cannot write: " + fs_to_utf8(target);
            return res;
        }
        bool write_failed = false;
        auto sink = [&](const char* d, size_t n) -> bool {
            ofs.write(d, static_cast<std::streamsize>(n));
            if (!ofs) {
                write_failed = true;
                return false;
            }
            bytes_done += n;
            return true;
        };
        std::string eerr;
        zipengine::Status st2 = zipengine::extract_entry(archive_path, ze, opts.password, sink, eerr);
        ofs.close();
        if (write_failed || !ofs) {
            std::error_code rec;
            fs::remove(target, rec);
            res.ok = false;
            res.code = ErrorCode::General;
            res.error = "error writing: " + fs_to_utf8(target);
            return res;
        }
        if (st2 != zipengine::Status::Ok) {
            std::error_code rec;
            fs::remove(target, rec);
            if (st2 == zipengine::Status::Cancelled) {
                res.ok = false;
                res.cancelled = true;
                res.code = ErrorCode::General;
                res.error = "Cancelled";
                return res;
            }
            res.ok = false;
            if (st2 == zipengine::Status::BadPassword && eerr.empty()) eerr = "Password required or wrong password";
            res.code = zip_status_code(st2);
            res.error = eerr.empty() ? "extraction failed" : eerr;
            return res;
        }
        apply_metadata(target, mode ? mode : 0644u, mtime, opts.preserve_permissions, opts.preserve_mtime);
        res.bytes += ze.uncomp_size;
        res.entries++;
        ++idx;
        if (!emit(clean)) {
            res.ok = false;
            res.cancelled = true;
            res.error = "Cancelled";
            return res;
        }
    }

    for (auto it = dirs.rbegin(); it != dirs.rend(); ++it) {
        apply_metadata(it->path, it->mode ? it->mode : 0755u, it->mtime, opts.preserve_permissions, opts.preserve_mtime);
    }
    return res;
}

} // namespace

// ---- public: extract -------------------------------------------------------

Result extract(const std::string& archive_path, const ExtractOptions& opts,
               const ProgressFn& progress, const OverwriteFn& ask) {
    Result res;
    fs::path dest = opts.destination.empty() ? fs::current_path() : fs_from_utf8(opts.destination);
    std::error_code ec;
    fs::create_directories(dest, ec);
    if (ec) {
        res.ok = false;
        res.code = ErrorCode::General;
        res.error = "cannot create destination: " + ec.message();
        return res;
    }

    // Pre-scan for progress totals and encryption detection (best effort).
    uint64_t total_bytes = 0;
    int total_entries = 0;
    ListResult pre = list(archive_path);
    bool has_encrypted = false;
    if (pre.ok) {
        total_bytes = pre.total_size;
        total_entries = static_cast<int>(pre.entries.size());
        for (const auto& en : pre.entries) {
            if (en.is_encrypted) has_encrypted = true;
        }
    }
    if (zipengine::looks_like_zip(archive_path) && has_encrypted) {
        return extract_zip_custom(archive_path, opts, dest, pre, progress, ask);
    }

    archive* a = archive_read_new();
    ReadGuard guard(a);
    if (!a) {
        res.ok = false;
        res.code = ErrorCode::General;
        res.error = "out of memory";
        return res;
    }
    std::string err = open_reader(a, archive_path);
    if (!err.empty()) {
        res.ok = false;
        res.code = classify_error_text(err);
        res.error = err;
        return res;
    }

    struct DeferredDir {
        fs::path path;
        uint32_t mode;
        int64_t mtime;
    };
    std::vector<DeferredDir> dirs;

    auto policy_for = [&](const fs::path& target, uint64_t size) {
        if (opts.overwrite != OverwritePolicy::Ask) return opts.overwrite;
        if (ask) {
            OverwritePolicy p = ask(fs_to_utf8(target), size);
            if (p != OverwritePolicy::Ask) return p;
        }
        return OverwritePolicy::Skip;
    };

    auto prepare_target = [&](fs::path& target, uint64_t size) -> bool {
        std::error_code sec;
        fs::file_status st = fs::symlink_status(target, sec);
        bool exists = fs::exists(st) || fs::is_symlink(st);
        if (!exists) return true;
        OverwritePolicy p = policy_for(target, size);
        if (p == OverwritePolicy::Skip) return false;
        if (p == OverwritePolicy::Rename) {
            target = fs_from_utf8(unique_name_utf8(target));
            return true;
        }
        std::error_code rec;
        fs::remove_all(target, rec);
        return true;
    };

    uint64_t bytes_done = 0;
    int idx = 0;
    archive_entry* e = nullptr;
    std::vector<char> buffer(kChunk);
    const std::string raw_name = derived_single_name(archive_path);

    auto emit = [&](int count, const std::string& name) -> bool {
        if (!progress) return true;
        Progress pr;
        pr.entry_index = count;
        pr.entry_count = total_entries;
        pr.bytes_done = bytes_done;
        pr.bytes_total = std::max(total_bytes, bytes_done);
        pr.current = name;
        return progress(pr);
    };

    bool saw_header = false;
    while (true) {
        int r = archive_read_next_header(a, &e);
        if (r == ARCHIVE_EOF) break;
        if (r < ARCHIVE_WARN) {
            res.ok = false;
            std::string msg = aerr(a, "corrupt or unsupported archive");
            res.code = classify_error_text(msg);
            res.error = msg;
            return res;
        }
        saw_header = true;
        const bool raw_bid = (archive_format(a) == ARCHIVE_FORMAT_RAW);
        std::string clean;
        if (raw_bid) {
            clean = raw_name;
            if (!sanitize_entry_path(clean, clean)) {
                res.skipped++;
                continue;
            }
        } else {
            const char* rawp = archive_entry_pathname_utf8(e);
            if (!rawp) rawp = archive_entry_pathname(e);
            if (!rawp || !sanitize_entry_path(rawp, clean)) {
                res.skipped++;
                continue;
            }
        }
        if (!matches_any(opts.include_patterns, clean)) continue;

        if (opts.max_entries > 0 && static_cast<uint64_t>(res.entries) >= opts.max_entries) {
            res.ok = false;
            res.code = ErrorCode::Blocked;
            res.error = "Extraction blocked: entry limit reached (" + std::to_string(opts.max_entries) + ")";
            return res;
        }

        ++idx;
        uint64_t esize = archive_entry_size_is_set(e) ? static_cast<uint64_t>(std::max<int64_t>(0, archive_entry_size(e))) : 0;
        auto ft = archive_entry_filetype(e);
        uint32_t mode = static_cast<uint32_t>(archive_entry_mode(e));
        int64_t mtime = archive_entry_mtime_is_set(e) ? static_cast<int64_t>(archive_entry_mtime(e)) : 0;
        fs::path target = dest / fs_from_utf8(clean);

        if (ft == AE_IFDIR) {
            std::error_code dec;
            fs::create_directories(target, dec);
            if (dec) {
                res.ok = false;
                res.code = ErrorCode::General;
                res.error = "cannot create directory: " + fs_to_utf8(target) + ": " + dec.message();
                return res;
            }
            dirs.push_back(DeferredDir{target, mode, mtime});
            res.entries++;
            if (!emit(idx, clean)) {
                res.ok = false;
                res.cancelled = true;
                res.error = "Cancelled";
                return res;
            }
            continue;
        }

        if (!raw_bid && archive_entry_is_encrypted(e)) {
            res.ok = false;
            res.code = ErrorCode::BadPassword;
            res.error = "This archive is encrypted; FreeRAR can decrypt ZIP/JAR archives (AES/ZipCrypto). "
                        "For other formats extract with 7z/unrar first.";
            return res;
        }

        const char* sl = archive_entry_symlink_utf8(e);
        if (!sl) sl = archive_entry_symlink(e);
        const char* hl = archive_entry_hardlink_utf8(e);
        if (!hl) hl = archive_entry_hardlink(e);

        if (ft == AE_IFLNK && sl) {
            if (opts.no_symlinks || !symlink_stays_inside(clean, sl)) {
                res.skipped++;
                continue;
            }
            std::error_code dec;
            fs::create_directories(target.parent_path(), dec);
            fs::path prepared = target;
            if (!prepare_target(prepared, 0)) {
                res.skipped++;
                continue;
            }
            std::error_code lec;
            fs::create_symlink(fs_from_utf8(sl), prepared, lec);
            if (lec) {
                res.skipped++;
                continue;
            }
            res.entries++;
            if (!emit(idx, clean)) {
                res.ok = false;
                res.cancelled = true;
                res.error = "Cancelled";
                return res;
            }
            continue;
        }

        if (hl && *hl) {
            std::string link_clean;
            if (!sanitize_entry_path(hl, link_clean)) {
                res.skipped++;
                continue;
            }
            fs::path link_target = dest / fs_from_utf8(link_clean);
            std::error_code lec;
            if (!fs::exists(link_target, lec)) {
                res.skipped++;
                continue;
            }
            std::error_code dec;
            fs::create_directories(target.parent_path(), dec);
            fs::path prepared = target;
            if (!prepare_target(prepared, 0)) {
                res.skipped++;
                continue;
            }
            fs::create_hard_link(link_target, prepared, lec);
            if (lec) {
                res.skipped++;
                continue;
            }
            res.entries++;
            if (!emit(idx, clean)) {
                res.ok = false;
                res.cancelled = true;
                res.error = "Cancelled";
                return res;
            }
            continue;
        }

        // Regular file (or unknown type treated as regular file).
        if (opts.max_file_bytes > 0 && esize > opts.max_file_bytes) {
            res.ok = false;
            res.code = ErrorCode::Blocked;
            res.error = "Extraction blocked: " + clean + " exceeds the single-file size limit";
            return res;
        }
        if (opts.max_total_bytes > 0 && res.bytes + esize > opts.max_total_bytes) {
            res.ok = false;
            res.code = ErrorCode::Blocked;
            res.error = "Extraction blocked: total extracted size limit reached";
            return res;
        }
        std::error_code dec;
        fs::create_directories(target.parent_path(), dec);
        if (dec) {
            res.ok = false;
            res.code = ErrorCode::General;
            res.error = "cannot create directory for " + clean + ": " + dec.message();
            return res;
        }
        if (!prepare_target(target, esize)) {
            res.skipped++;
            continue;
        }
        std::ofstream ofs(target, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            res.ok = false;
            res.code = ErrorCode::General;
            res.error = "cannot write: " + fs_to_utf8(target);
            return res;
        }
        bool failed = false;
        bool blocked = false;
        std::string fail_msg;
        bool cancelled = false;
        uint64_t entry_bytes = 0;
        while (true) {
            la_ssize_t n = archive_read_data(a, buffer.data(), buffer.size());
            if (n < 0) {
                failed = true;
                fail_msg = aerr(a, "error reading archive data");
                break;
            }
            if (n == 0) break;
            ofs.write(buffer.data(), static_cast<std::streamsize>(n));
            if (!ofs) {
                failed = true;
                fail_msg = "error writing: " + fs_to_utf8(target);
                break;
            }
            entry_bytes += static_cast<uint64_t>(n);
            bytes_done += static_cast<uint64_t>(n);
            if (opts.max_file_bytes > 0 && entry_bytes > opts.max_file_bytes) {
                blocked = true;
                fail_msg = "Extraction blocked: " + clean + " exceeds the single-file size limit";
                break;
            }
            if (opts.max_total_bytes > 0 && res.bytes + entry_bytes > opts.max_total_bytes) {
                blocked = true;
                fail_msg = "Extraction blocked: total extracted size limit reached";
                break;
            }
            if (!emit(idx, clean)) {
                cancelled = true;
                break;
            }
        }
        (void)esize;
        ofs.close();
        if (cancelled) {
            std::error_code rec;
            fs::remove(target, rec);
            res.ok = false;
            res.cancelled = true;
            res.error = "Cancelled";
            return res;
        }
        if (blocked) {
            std::error_code rec;
            fs::remove(target, rec);
            res.ok = false;
            res.code = ErrorCode::Blocked;
            res.error = fail_msg;
            return res;
        }
        if (failed) {
            std::error_code rec;
            fs::remove(target, rec);
            res.ok = false;
            res.code = classify_error_text(fail_msg);
            res.error = fail_msg;
            return res;
        }
        res.bytes += entry_bytes;
        apply_metadata(target, mode, mtime, opts.preserve_permissions, opts.preserve_mtime);
        res.entries++;
        if (!emit(idx, clean)) {
            res.ok = false;
            res.cancelled = true;
            res.error = "Cancelled";
            return res;
        }
    }

    if (!saw_header) {
        return make_fail(ErrorCode::Unsupported, "Unrecognized archive format (empty or not an archive)");
    }

    // Apply directory permissions/mtimes last (deepest first) so read-only
    // directories do not block their own children.
    for (auto it = dirs.rbegin(); it != dirs.rend(); ++it) {
        apply_metadata(it->path, it->mode, it->mtime, opts.preserve_permissions, opts.preserve_mtime);
    }
    return res;
}

// ---- public: test ----------------------------------------------------------

Result test(const std::string& archive_path, const ProgressFn& progress, const std::string& password) {
    Result res;
    uint64_t total_bytes = 0;
    int total_entries = 0;
    bool has_encrypted = false;
    {
        ListResult lr = list(archive_path);
        if (lr.ok) {
            total_bytes = lr.total_size;
            total_entries = static_cast<int>(lr.entries.size());
            for (const auto& en : lr.entries) {
                if (en.is_encrypted) has_encrypted = true;
            }
        }
    }

    if (zipengine::looks_like_zip(archive_path) && has_encrypted) {
        std::vector<zipengine::Entry> entries;
        std::string err;
        zipengine::Status st = zipengine::read_directory(archive_path, entries, err);
        if (st != zipengine::Status::Ok) {
            res.ok = false;
            res.code = zip_status_code(st);
            res.error = err.empty() ? "cannot read ZIP directory" : err;
            return res;
        }
        uint64_t done = 0;
        int idx = 0;
        for (const auto& ze : entries) {
            ++idx;
            if (ze.is_dir()) {
                res.entries++;
                continue;
            }
            std::string eerr;
            auto sink = [&](const char*, size_t n) -> bool {
                done += n;
                res.bytes = done;
                if (progress) {
                    Progress pr;
                    pr.entry_index = idx;
                    pr.entry_count = static_cast<int>(entries.size());
                    pr.bytes_done = done;
                    pr.bytes_total = std::max(total_bytes, done);
                    pr.current = ze.name;
                    if (!progress(pr)) return false;
                }
                return true;
            };
            zipengine::Status st2 = zipengine::extract_entry(archive_path, ze, password, sink, eerr);
            if (st2 == zipengine::Status::Cancelled) {
                res.ok = false;
                res.cancelled = true;
                res.code = ErrorCode::General;
                res.error = "Cancelled";
                return res;
            }
            if (st2 != zipengine::Status::Ok) {
                res.ok = false;
                if (st2 == zipengine::Status::BadPassword && eerr.empty()) eerr = "Password required or wrong password";
                res.code = zip_status_code(st2);
                res.error = ze.name + ": " + (eerr.empty() ? "test failed" : eerr);
                return res;
            }
            res.entries++;
        }
        return res;
    }

    archive* a = archive_read_new();
    ReadGuard guard(a);
    if (!a) {
        res.ok = false;
        res.code = ErrorCode::General;
        res.error = "out of memory";
        return res;
    }
    std::string err = open_reader(a, archive_path);
    if (!err.empty()) {
        res.ok = false;
        res.code = classify_error_text(err);
        res.error = err;
        return res;
    }
    archive_entry* e = nullptr;
    std::vector<char> buffer(kChunk);
    uint64_t done = 0;
    int idx = 0;
    bool saw_header = false;
    while (true) {
        int r = archive_read_next_header(a, &e);
        if (r == ARCHIVE_EOF) break;
        if (r < ARCHIVE_WARN) {
            res.ok = false;
            std::string msg = aerr(a, "corrupt archive");
            res.code = classify_error_text(msg);
            res.error = msg;
            return res;
        }
        saw_header = true;
        const char* p = archive_entry_pathname_utf8(e);
        if (!p) p = archive_entry_pathname(e);
        std::string name = p ? p : "";
        if (archive_format(a) == ARCHIVE_FORMAT_RAW && (name.empty() || name == "data")) {
            name = derived_single_name(archive_path);
        }
        if (archive_entry_is_encrypted(e) && archive_format(a) != ARCHIVE_FORMAT_RAW) {
            res.ok = false;
            res.code = ErrorCode::BadPassword;
            res.error = name + ": this archive is encrypted; FreeRAR can only decrypt ZIP/JAR archives (AES/ZipCrypto)";
            return res;
        }
        ++idx;
        while (true) {
            la_ssize_t n = archive_read_data(a, buffer.data(), buffer.size());
            if (n < 0) {
                res.ok = false;
                std::string msg = name + ": " + aerr(a, "data check failed");
                res.code = classify_error_text(msg);
                res.error = msg;
                return res;
            }
            if (n == 0) break;
            done += static_cast<uint64_t>(n);
            res.bytes = done;
            if (progress) {
                Progress pr;
                pr.entry_index = idx;
                pr.entry_count = total_entries;
                pr.bytes_done = done;
                pr.bytes_total = std::max(total_bytes, done);
                pr.current = name;
                if (!progress(pr)) {
                    res.ok = false;
                    res.cancelled = true;
                    res.code = ErrorCode::General;
                    res.error = "Cancelled";
                    return res;
                }
            }
        }
        res.entries++;
    }
    if (!saw_header && !zipengine::looks_like_zip(archive_path)) {
        res.ok = false;
        res.code = ErrorCode::Unsupported;
        res.error = "Unrecognized archive format (empty or not an archive)";
        return res;
    }
    return res;
}

// ---- public: read_entry / extract_entry_to / convert -----------------------

ReadEntryResult read_entry(const std::string& archive_path, const std::string& entry_path,
                           std::string& data, uint64_t max_bytes, const std::string& password) {
    ReadEntryResult out;
    std::string want = entry_path;
    while (!want.empty() && want.back() == '/') want.pop_back();
    data.clear();

    if (zipengine::looks_like_zip(archive_path)) {
        std::vector<zipengine::Entry> entries;
        std::string err;
        zipengine::Status st = zipengine::read_directory(archive_path, entries, err);
        if (st != zipengine::Status::Ok && st != zipengine::Status::Unsupported) {
            out.code = zip_status_code(st);
            out.error = err;
            return out;
        }
        if (st == zipengine::Status::Ok) {
            const zipengine::Entry* found = nullptr;
            for (const auto& ze : entries) {
                std::string n = ze.name;
                while (!n.empty() && n.back() == '/') n.pop_back();
                if (ze.name == entry_path || n == want) {
                    found = &ze;
                    break;
                }
            }
            if (found) {
                if (found->is_dir()) {
                    out.code = ErrorCode::General;
                    out.error = "Entry is a folder";
                    return out;
                }
                out.is_symlink = found->is_symlink();
                uint64_t full = 0;
                auto sink = [&](const char* d, size_t n) -> bool {
                    if (data.size() < max_bytes) {
                        size_t take = static_cast<size_t>(std::min<uint64_t>(n, max_bytes - data.size()));
                        data.append(d, take);
                    }
                    full += n;
                    return true;
                };
                std::string eerr;
                zipengine::Status st2 = zipengine::extract_entry(archive_path, *found, password, sink, eerr);
                if (st2 != zipengine::Status::Ok) {
                    out.code = zip_status_code(st2);
                    if (st2 == zipengine::Status::BadPassword && eerr.empty()) eerr = "Password required or wrong password";
                    out.error = eerr;
                    return out;
                }
                out.ok = true;
                out.code = ErrorCode::Ok;
                out.full_size = full;
                out.truncated = full > max_bytes;
                return out;
            }
        }
    }

    archive* a = archive_read_new();
    ReadGuard guard(a);
    if (!a) {
        out.error = "out of memory";
        return out;
    }
    std::string err = open_reader(a, archive_path);
    if (!err.empty()) {
        out.code = classify_error_text(err);
        out.error = err;
        return out;
    }
    archive_entry* e = nullptr;
    std::vector<char> buffer(kChunk);
    uint64_t full = 0;
    bool found = false;
    const std::string raw_name = derived_single_name(archive_path);
    while (true) {
        int r = archive_read_next_header(a, &e);
        if (r == ARCHIVE_EOF) break;
        if (r < ARCHIVE_WARN) {
            out.code = classify_error_text(aerr(a, "corrupt archive"));
            out.error = aerr(a, "corrupt archive");
            return out;
        }
        const char* p = archive_entry_pathname_utf8(e);
        if (!p) p = archive_entry_pathname(e);
        std::string name = p ? p : "";
        bool raw_bid = (archive_format(a) == ARCHIVE_FORMAT_RAW);
        if (raw_bid && (name.empty() || name == "data")) name = raw_name;
        std::string n = name;
        while (!n.empty() && n.back() == '/') n.pop_back();
        if (name != entry_path && n != want) continue;
        found = true;
        if (archive_entry_filetype(e) == AE_IFDIR) {
            out.code = ErrorCode::General;
            out.error = "Entry is a folder";
            return out;
        }
        out.is_symlink = (archive_entry_filetype(e) == AE_IFLNK);
        if (archive_entry_is_encrypted(e) && !raw_bid) {
            out.code = ErrorCode::BadPassword;
            out.error = "This archive is encrypted; FreeRAR can only decrypt ZIP/JAR archives (AES/ZipCrypto)";
            return out;
        }
        while (true) {
            la_ssize_t got = archive_read_data(a, buffer.data(), buffer.size());
            if (got < 0) {
                out.code = classify_error_text(aerr(a, "error reading entry"));
                out.error = aerr(a, "error reading entry");
                return out;
            }
            if (got == 0) break;
            if (data.size() < max_bytes) {
                size_t take = static_cast<size_t>(std::min<uint64_t>(static_cast<uint64_t>(got), max_bytes - data.size()));
                data.append(buffer.data(), take);
            }
            full += static_cast<uint64_t>(got);
        }
        break;
    }
    if (!found) {
        out.code = ErrorCode::General;
        out.error = "Entry not found: " + entry_path;
        return out;
    }
    out.ok = true;
    out.code = ErrorCode::Ok;
    out.full_size = full;
    out.truncated = full > max_bytes;
    return out;
}

namespace {

struct TempDirGuard {
    fs::path path;
    ~TempDirGuard() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

fs::path make_temp_dir(const char* prefix) {
    fs::path base = fs::temp_directory_path();
    std::string name = std::string(prefix) + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    fs::path dir = base / name;
    std::error_code ec;
    for (int i = 0; i < 50 && (fs::exists(dir, ec) || fs::is_symlink(fs::symlink_status(dir, ec))); ++i) {
        name = std::string(prefix) + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(i);
        dir = base / name;
    }
    fs::create_directories(dir, ec);
    return ec ? fs::path() : dir;
}

} // namespace

Result extract_entry_to(const std::string& archive_path, const std::string& entry_path,
                        const std::string& dest_file, const std::string& password) {
    if (dest_file.empty()) return make_fail(ErrorCode::General, "no destination file");
    fs::path target = fs_from_utf8(dest_file);
    std::error_code ec;
    if (!target.parent_path().empty()) {
        fs::create_directories(target.parent_path(), ec);
        if (ec) return make_fail(ErrorCode::General, "cannot create destination folder: " + ec.message());
    }
    fs::path tmp = make_temp_dir("freerar-one-");
    if (tmp.empty()) return make_fail(ErrorCode::General, "cannot create temporary directory");
    TempDirGuard guard{tmp};

    ExtractOptions o;
    o.destination = fs_to_utf8(tmp);
    o.overwrite = OverwritePolicy::Overwrite;
    o.include_patterns = {std::string("=") + entry_path};
    o.password = password;
    o.preserve_permissions = true;
    o.preserve_mtime = true;
    Result r = extract(archive_path, o, {}, {});
    if (!r.ok) return r;

    fs::path src;
    std::error_code itec;
    for (fs::recursive_directory_iterator it(tmp, fs::directory_options::skip_permission_denied, itec), end;
         it != end; it.increment(itec)) {
        std::error_code sec;
        fs::file_status st = fs::symlink_status(it->path(), sec);
        if (fs::is_symlink(st) || fs::is_regular_file(st)) {
            src = it->path();
            break;
        }
        if (itec) break;
    }
    if (src.empty()) return make_fail(ErrorCode::General, "Entry not found or empty: " + entry_path);

    std::error_code rec;
    fs::file_status tst = fs::symlink_status(target, rec);
    if (fs::exists(tst) || fs::is_symlink(tst)) fs::remove_all(target, rec);
    fs::rename(src, target, rec);
    if (rec) {
        rec.clear();
        fs::copy_file(src, target, fs::copy_options::overwrite_existing, rec);
        if (rec) return make_fail(ErrorCode::General, "cannot write " + dest_file + ": " + rec.message());
    }
    Result ok;
    ok.ok = true;
    ok.entries = 1;
    return ok;
}

Result convert(const std::string& source, const std::string& destination,
               const CreateOptions& create_opts, const ExtractOptions& source_opts,
               const ProgressFn& progress) {
    fs::path tmp = make_temp_dir("freerar-convert-");
    if (tmp.empty()) return make_fail(ErrorCode::General, "cannot create temporary directory");
    TempDirGuard guard{tmp};

    ExtractOptions eo = source_opts;
    eo.destination = fs_to_utf8(tmp);
    eo.overwrite = OverwritePolicy::Overwrite;
    eo.include_patterns.clear();
    eo.max_entries = 0;
    eo.max_total_bytes = 0;
    eo.max_file_bytes = 0;
    Result er = extract(source, eo, progress, {});
    if (!er.ok) return er;

    std::vector<fs::path> kids;
    std::error_code itec;
    for (fs::directory_iterator it(tmp, fs::directory_options::skip_permission_denied, itec), end; it != end;
         it.increment(itec)) {
        kids.push_back(it->path());
        if (itec) break;
    }
    std::sort(kids.begin(), kids.end());
    std::vector<std::string> inputs;
    for (const auto& k : kids) inputs.push_back(fs_to_utf8(k));
    if (inputs.empty()) return make_fail(ErrorCode::General, "archive is empty: nothing to convert");
    return create(destination, inputs, create_opts, progress);
}

// ---- public: create --------------------------------------------------------

Result create(const std::string& archive_path, const std::vector<std::string>& inputs,
              const CreateOptions& opts, const ProgressFn& progress) {
    Result res;
    if (inputs.empty()) {
        res.ok = false;
        res.error = "no input files";
        return res;
    }
    if (archive_path.empty()) {
        res.ok = false;
        res.error = "no output archive path";
        return res;
    }

    // Collect inputs.
    std::vector<Item> items;
    std::vector<std::string> collect_errors;
    std::set<std::string> seen;
    for (const auto& in : inputs) {
        fs::path p = fs_from_utf8(in);
        std::error_code ec;
        std::string base = fs_to_utf8(p.filename());
        if (base.empty()) base = fs_to_utf8(p.lexically_normal().filename());
        if (base.empty() || base == "/" || base == ".") {
            collect_errors.push_back("invalid input path: " + in);
            continue;
        }
        if (seen.count(base)) {
            fs::path alt = unique_archive_member_name(base, seen);
            base = fs_to_utf8(alt);
        }
        seen.insert(base);
        size_t before = items.size();
        collect_item(p, base, opts, items, collect_errors);
        if (items.size() == before && collect_errors.empty()) {
            collect_errors.push_back("nothing to archive: " + in);
        }
        // Guard against duplicates inside the newly added tree.
        for (size_t i = before; i < items.size(); ++i) {
            (void)i;
        }
    }
    if (items.empty()) {
        res.ok = false;
        res.code = ErrorCode::General;
        res.error = collect_errors.empty() ? "no input files" : collect_errors.front();
        return res;
    }

    if (is_single_file_format(opts.format)) {
        if (inputs.size() != 1 || items.size() != 1 || !items[0].is_reg) {
            return make_fail(ErrorCode::General,
                             std::string(format_name(opts.format)) +
                                 " is a single-file compression format; give exactly one regular file "
                                 "(use tar.gz / tar.xz / tar.zst / tar.lz4 for archives)");
        }
    }

    if (opts.format == Format::Jar) {
        bool has_manifest = false;
        for (const auto& it : items) {
            if (lower_ascii(it.name) == "meta-inf/manifest.mf") has_manifest = true;
        }
        if (!has_manifest) {
            Item dir_item;
            dir_item.name = "META-INF/";
            dir_item.is_dir = true;
            dir_item.synthetic = true;
            Item man;
            man.name = "META-INF/MANIFEST.MF";
            man.synthetic = true;
            man.data = std::string("Manifest-Version: 1.0\r\nCreated-By: FreeRAR ") + kVersion + "\r\n\r\n";
            items.insert(items.begin(), man);
            items.insert(items.begin(), dir_item);
        }
    }

    uint64_t total_bytes = 0;
    for (const auto& it : items) {
        if (it.synthetic) {
            total_bytes += it.data.size();
        } else if (it.is_reg) {
            std::error_code sec;
            auto sz = fs::file_size(it.path, sec);
            if (!sec) total_bytes += sz;
        }
    }

    fs::path out_path = fs_from_utf8(archive_path);
    std::string tmp_path = archive_path + ".part-" +
                           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    fs::path tmp_fs = fs_from_utf8(tmp_path);

    // Encrypted ZIP / JAR creation goes through the built-in ZIP engine.
    if (!opts.password.empty()) {
        if (opts.format != Format::Zip && opts.format != Format::Jar) {
            return make_fail(ErrorCode::Unsupported,
                             "encryption is only supported for ZIP and JAR archives (AES-256 or ZipCrypto)");
        }
        std::vector<zipengine::CreateItem> zi;
        zi.reserve(items.size());
        for (const auto& it : items) {
            zipengine::CreateItem z;
            z.name = it.name;
            z.is_dir = it.is_dir;
            z.synthetic = it.synthetic;
            z.data = it.data;
            std::error_code sec;
            if (it.is_symlink && !opts.follow_symlinks) {
                z.is_symlink = true;
                z.link_target = fs_to_utf8(fs::read_symlink(it.path, sec));
                if (sec) return make_fail(ErrorCode::General, "cannot read symlink: " + fs_to_utf8(it.path));
                z.mode = 0777;
                z.mtime = static_cast<int64_t>(std::time(nullptr));
            } else if (it.is_dir) {
                z.mode = perms_to_unix(fs::status(it.path, sec).permissions());
                if (z.mode == 0) z.mode = 0755;
                z.mtime = static_cast<int64_t>(std::time(nullptr));
            } else if (it.synthetic) {
                z.mode = 0644;
                z.mtime = static_cast<int64_t>(std::time(nullptr));
                z.size = it.data.size();
            } else {
                z.source = fs_to_utf8(it.path);
                fs::file_status st = fs::symlink_status(it.path, sec);
                z.mode = perms_to_unix(st.permissions());
                if (z.mode == 0) z.mode = 0644;
                z.mtime = filetime_to_time_t(fs::last_write_time(it.path, sec));
                if (sec) z.mtime = 0;
                auto sz = fs::file_size(it.path, sec);
                if (sec) return make_fail(ErrorCode::General, "cannot read file size: " + fs_to_utf8(it.path));
                z.size = sz;
            }
            zi.push_back(std::move(z));
        }
        zipengine::CreateParams zp;
        zp.crypto = opts.use_zipcrypto ? zipengine::Crypto::ZipCrypto : zipengine::Crypto::Aes256;
        zp.password = opts.password;
        zp.level = opts.level;
        zp.tmp_path = tmp_path;
        int zidx = 0;
        std::string zlast;
        auto zprog = [&](uint64_t done, uint64_t total, const std::string& iname) -> bool {
            if (iname != zlast) {
                zlast = iname;
                ++zidx;
            }
            if (!progress) return true;
            Progress pr;
            pr.entry_index = zidx;
            pr.entry_count = static_cast<int>(zi.size());
            pr.bytes_done = done;
            pr.bytes_total = std::max(total, done);
            pr.current = iname;
            return progress(pr);
        };
        std::string zerr;
        zipengine::Status zst = zipengine::create_zip(zp, zi, zprog, zerr);
        if (zst != zipengine::Status::Ok) {
            std::error_code rec;
            fs::remove(tmp_fs, rec);
            if (zst == zipengine::Status::Cancelled) {
                Result cr = make_fail(ErrorCode::General, "Cancelled");
                cr.cancelled = true;
                return cr;
            }
            return make_fail(zip_status_code(zst), zerr.empty() ? "failed to create encrypted archive" : zerr);
        }
        std::error_code rec;
        fs::rename(tmp_fs, out_path, rec);
#ifdef _WIN32
        if (rec) {
            std::error_code rec2;
            fs::remove(out_path, rec2);
            rec.clear();
            fs::rename(tmp_fs, out_path, rec);
        }
#endif
        if (rec) {
            std::error_code rec2;
            fs::remove(tmp_fs, rec2);
            return make_fail(ErrorCode::General, "cannot move archive into place: " + rec.message());
        }
        res.entries = static_cast<int>(zi.size());
        res.bytes = total_bytes;
        return res;
    }

    archive* a = archive_write_new();
    WriteGuard guard(a);
    if (!a) {
        res.ok = false;
        res.error = "out of memory";
        return res;
    }

    auto opt = [&](const char* module, const char* key, const std::string& val) -> int {
        return archive_write_set_format_option(a, module, key, val.c_str());
    };
    auto fopt = [&](const char* key, const std::string& val) -> int {
        return archive_write_set_filter_option(a, nullptr, key, val.c_str());
    };
    std::string lvl = std::to_string(std::clamp(opts.level, 0, 9));

    switch (opts.format) {
        case Format::SevenZip: {
            archive_write_set_format_7zip(a);
            if (opts.level == 0) {
                opt("7zip", "compression", "store");
            } else {
                opt("7zip", "compression", "lzma2");
                opt("7zip", "compression-level", lvl);
            }
            break;
        }
        case Format::Zip:
        case Format::Jar: {
            archive_write_set_format_zip(a);
            if (opts.level == 0) {
                opt("zip", "compression", "store");
            } else {
                opt("zip", "compression", "deflate");
                opt("zip", "compression-level", lvl);
            }
            break;
        }
        case Format::Tar:
            archive_write_set_format_pax_restricted(a);
            break;
        case Format::TarGz:
            archive_write_set_format_pax_restricted(a);
            archive_write_add_filter_gzip(a);
            fopt("compression-level", lvl);
            break;
        case Format::TarXz:
            archive_write_set_format_pax_restricted(a);
            archive_write_add_filter_xz(a);
            fopt("compression-level", lvl);
            break;
        case Format::TarBz2:
            archive_write_set_format_pax_restricted(a);
            archive_write_add_filter_bzip2(a);
            fopt("compression-level", lvl);
            break;
        case Format::TarZst:
            archive_write_set_format_pax_restricted(a);
            archive_write_add_filter_zstd(a);
            fopt("compression-level", lvl);
            break;
        case Format::TarLz4:
            archive_write_set_format_pax_restricted(a);
            archive_write_add_filter_lz4(a);
            fopt("compression-level", lvl);
            break;
        case Format::Gz:
            archive_write_set_format_raw(a);
            archive_write_add_filter_gzip(a);
            fopt("compression-level", lvl);
            break;
        case Format::Bz2:
            archive_write_set_format_raw(a);
            archive_write_add_filter_bzip2(a);
            fopt("compression-level", lvl);
            break;
        case Format::Xz:
            archive_write_set_format_raw(a);
            archive_write_add_filter_xz(a);
            fopt("compression-level", lvl);
            break;
        case Format::Zst:
            archive_write_set_format_raw(a);
            archive_write_add_filter_zstd(a);
            fopt("compression-level", lvl);
            break;
        case Format::Lz4:
            archive_write_set_format_raw(a);
            archive_write_add_filter_lz4(a);
            fopt("compression-level", lvl);
            break;
        case Format::Cpio:
            archive_write_set_format_cpio_newc(a);
            break;
        case Format::Ar:
            archive_write_set_format_ar_svr4(a);
            break;
        case Format::Iso:
            archive_write_set_format_iso9660(a);
            break;
        case Format::Xar:
            archive_write_set_format_xar(a);
            break;
    }

    std::string err = open_writer(a, tmp_path);
    if (!err.empty()) {
        res.ok = false;
        res.error = err;
        return res;
    }

    auto abort_cleanup = [&]() {
        archive_write_close(a);
        archive_write_free(a);
        guard.a = nullptr;
        std::error_code ec;
        fs::remove(tmp_fs, ec);
    };

    uint64_t bytes_done = 0;
    int idx = 0;
    std::vector<char> buffer(kChunk);
    int total_entries = static_cast<int>(items.size());

    auto emit = [&](const std::string& name) -> bool {
        if (!progress) return true;
        Progress pr;
        pr.entry_index = idx;
        pr.entry_count = total_entries;
        pr.bytes_done = bytes_done;
        pr.bytes_total = std::max(total_bytes, bytes_done);
        pr.current = name;
        return progress(pr);
    };

    for (const auto& it : items) {
        ++idx;
        if (it.synthetic) {
            archive_entry* se = archive_entry_new();
            if (!se) {
                res.ok = false;
                res.code = ErrorCode::General;
                res.error = "out of memory";
                abort_cleanup();
                return res;
            }
            archive_entry_set_pathname_utf8(se, it.name.c_str());
            if (it.is_dir) {
                archive_entry_set_filetype(se, AE_IFDIR);
                archive_entry_set_perm(se, 0755);
                archive_entry_set_size(se, 0);
            } else {
                archive_entry_set_filetype(se, AE_IFREG);
                archive_entry_set_perm(se, 0644);
                archive_entry_set_size(se, static_cast<la_int64_t>(it.data.size()));
            }
            archive_entry_set_mtime(se, std::time(nullptr), 0);
            int shr = archive_write_header(a, se);
            archive_entry_free(se);
            if (shr < ARCHIVE_WARN) {
                res.ok = false;
                res.code = ErrorCode::General;
                res.error = aerr(a, "cannot write header");
                abort_cleanup();
                return res;
            }
            if (!it.is_dir && !it.data.empty()) {
                la_ssize_t w = archive_write_data(a, it.data.data(), it.data.size());
                if (w < 0 || static_cast<size_t>(w) != it.data.size()) {
                    res.ok = false;
                    res.code = ErrorCode::General;
                    res.error = aerr(a, "error writing data");
                    abort_cleanup();
                    return res;
                }
                bytes_done += it.data.size();
            }
            res.entries++;
            if (!emit(it.name)) {
                abort_cleanup();
                res.ok = false;
                res.cancelled = true;
                res.error = "Cancelled";
                return res;
            }
            continue;
        }
        std::error_code sec;
        fs::file_status fs_st = fs::symlink_status(it.path, sec);
        fs::file_status& st = fs_st;
        if (sec) {
            res.ok = false;
            res.error = "cannot stat: " + fs_to_utf8(it.path);
            abort_cleanup();
            return res;
        }
        if (it.is_symlink && opts.follow_symlinks) {
            st = fs::status(it.path, sec);
        }
        uint32_t perm = perms_to_unix(st.permissions());
        if (perm == 0) perm = it.is_dir ? 0755 : 0644;
        int64_t mtime = filetime_to_time_t(fs::last_write_time(it.path, sec));
        if (sec) mtime = 0;

        std::string name = it.name;
        if (opts.follow_symlinks && fs::is_directory(st)) {
            if (name.empty() || name.back() != '/') name += '/';
        } else if (it.is_dir) {
            if (name.empty() || name.back() != '/') name += '/';
        }

        archive_entry* e = archive_entry_new();
        if (!e) {
            res.ok = false;
            res.error = "out of memory";
            abort_cleanup();
            return res;
        }
        archive_entry_set_pathname_utf8(e, name.c_str());
        archive_entry_set_perm(e, perm);
        archive_entry_set_mtime(e, static_cast<time_t>(mtime), 0);
        if (opts.follow_symlinks) st = fs::status(it.path, sec);

        int hr = ARCHIVE_OK;
        if (it.is_symlink && !opts.follow_symlinks) {
            std::string link_target = fs_to_utf8(fs::read_symlink(it.path, sec));
            if (sec) {
                archive_entry_free(e);
                res.ok = false;
                res.error = "cannot read symlink: " + fs_to_utf8(it.path);
                abort_cleanup();
                return res;
            }
            archive_entry_set_filetype(e, AE_IFLNK);
            archive_entry_set_perm(e, perm);
            archive_entry_set_symlink_utf8(e, link_target.c_str());
            archive_entry_set_size(e, 0);
            hr = archive_write_header(a, e);
            archive_entry_free(e);
            if (hr < ARCHIVE_WARN) {
                res.ok = false;
                res.error = aerr(a, "cannot write header");
                abort_cleanup();
                return res;
            }
            res.entries++;
            if (!emit(name)) {
                abort_cleanup();
                res.ok = false;
                res.cancelled = true;
                res.error = "Cancelled";
                return res;
            }
            continue;
        }

        if (it.is_dir) {
            archive_entry_set_filetype(e, AE_IFDIR);
            archive_entry_set_size(e, 0);
            hr = archive_write_header(a, e);
            archive_entry_free(e);
            if (hr < ARCHIVE_WARN) {
                res.ok = false;
                res.error = aerr(a, "cannot write header");
                abort_cleanup();
                return res;
            }
            res.entries++;
            if (!emit(name)) {
                abort_cleanup();
                res.ok = false;
                res.cancelled = true;
                res.error = "Cancelled";
                return res;
            }
            continue;
        }

        // Regular file.
        auto sz = fs::file_size(it.path, sec);
        if (sec) {
            archive_entry_free(e);
            res.ok = false;
            res.error = "cannot read file size: " + fs_to_utf8(it.path);
            abort_cleanup();
            return res;
        }
        std::ifstream ifs(it.path, std::ios::binary);
        if (!ifs) {
            archive_entry_free(e);
            res.ok = false;
            res.error = "cannot open: " + fs_to_utf8(it.path);
            abort_cleanup();
            return res;
        }
        archive_entry_set_filetype(e, AE_IFREG);
        archive_entry_set_size(e, static_cast<la_int64_t>(sz));
        hr = archive_write_header(a, e);
        archive_entry_free(e);
        if (hr < ARCHIVE_WARN) {
            res.ok = false;
            res.error = aerr(a, "cannot write header");
            abort_cleanup();
            return res;
        }
        bool cancelled = false;
        bool failed = false;
        std::string fail_msg;
        uint64_t written = 0;
        while (true) {
            ifs.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            std::streamsize got = ifs.gcount();
            if (got > 0) {
                la_ssize_t w = archive_write_data(a, buffer.data(), static_cast<size_t>(got));
                if (w < 0) {
                    failed = true;
                    fail_msg = aerr(a, "error writing data");
                    break;
                }
                written += static_cast<uint64_t>(got);
                bytes_done += static_cast<uint64_t>(got);
            }
            if (!ifs && !ifs.eof()) {
                failed = true;
                fail_msg = "read error: " + fs_to_utf8(it.path);
                break;
            }
            if (ifs.eof()) break;
            if (!emit(name)) {
                cancelled = true;
                break;
            }
        }
        // Pad if the file shrank while being read.
        if (!failed && !cancelled && written < static_cast<uint64_t>(sz)) {
            std::vector<char> zeros(static_cast<size_t>(std::min<uint64_t>(kChunk, static_cast<uint64_t>(sz) - written)), 0);
            uint64_t remaining = static_cast<uint64_t>(sz) - written;
            while (remaining > 0) {
                size_t step = static_cast<size_t>(std::min<uint64_t>(zeros.size(), remaining));
                if (archive_write_data(a, zeros.data(), step) < 0) {
                    failed = true;
                    fail_msg = aerr(a, "error writing data");
                    break;
                }
                remaining -= step;
                bytes_done += step;
            }
        }
        if (cancelled) {
            abort_cleanup();
            res.ok = false;
            res.cancelled = true;
            res.error = "Cancelled";
            return res;
        }
        if (failed) {
            abort_cleanup();
            res.ok = false;
            res.error = fail_msg;
            return res;
        }
        res.entries++;
    }

    int cr = archive_write_close(a);
    if (cr < ARCHIVE_OK) {
        std::string msg = aerr(a, "cannot finish archive");
        abort_cleanup();
        res.ok = false;
        res.error = msg;
        return res;
    }
    archive_write_free(a);
    guard.a = nullptr;

    std::error_code rec;
    fs::rename(tmp_fs, out_path, rec);
#ifdef _WIN32
    if (rec) {
        std::error_code rec2;
        fs::remove(out_path, rec2);
        rec.clear();
        fs::rename(tmp_fs, out_path, rec);
    }
#endif
    if (rec) {
        std::error_code rec2;
        fs::remove(tmp_fs, rec2);
        res.ok = false;
        res.error = "cannot move archive into place: " + rec.message();
        return res;
    }
    res.bytes = bytes_done;
    return res;
}

} // namespace freerar
