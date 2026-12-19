// FreeRAR — built-in ZIP engine with AES / ZipCrypto support (implementation)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "zip_engine.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

#include <openssl/evp.h>
#include <openssl/rand.h>
#include <zlib.h>

namespace freerar::zipengine {
namespace {

std::filesystem::path u8p(const std::string& s) {
#if defined(__cpp_char8_t)
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
#else
    return std::filesystem::u8path(s);
#endif
}

constexpr uint32_t kSigLocal = 0x04034b50;
constexpr uint32_t kSigCentral = 0x02014b50;
constexpr uint32_t kSigEocd = 0x06054b50;
constexpr uint32_t kSigZip64Eocd = 0x06064b50;
constexpr uint32_t kSigZip64Locator = 0x07064b50;

uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
uint64_t rd64(const uint8_t* p) {
    return static_cast<uint64_t>(rd32(p)) | (static_cast<uint64_t>(rd32(p + 4)) << 32);
}

void put16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(static_cast<uint8_t>(x & 0xFF));
    v.push_back(static_cast<uint8_t>((x >> 8) & 0xFF));
}
void put32(std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 0; i < 4; ++i) v.push_back(static_cast<uint8_t>((x >> (8 * i)) & 0xFF));
}
void put64(std::vector<uint8_t>& v, uint64_t x) {
    for (int i = 0; i < 8; ++i) v.push_back(static_cast<uint8_t>((x >> (8 * i)) & 0xFF));
}

const uint32_t* crc_table() {
    static uint32_t table[256];
    static bool built = false;
    if (!built) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        built = true;
    }
    return table;
}

uint32_t crc_update(uint32_t crc, uint8_t b) {
    return crc_table()[(crc ^ b) & 0xFF] ^ (crc >> 8);
}

const uint16_t kCp437[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF,
    0x00EE, 0x00EC, 0x00C4, 0x00C5, 0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
    0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192, 0x00E1, 0x00ED, 0x00F3, 0x00FA,
    0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557,
    0x255D, 0x255C, 0x255B, 0x2510, 0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559,
    0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4,
    0x221E, 0x03C6, 0x03B5, 0x2229, 0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};

void append_utf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

std::string decode_name(const uint8_t* p, size_t n, bool utf8_flag) {
    if (utf8_flag) return std::string(reinterpret_cast<const char*>(p), n);
    std::string out;
    out.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        uint8_t c = p[i];
        if (c < 0x80) out += static_cast<char>(c);
        else append_utf8(out, kCp437[c - 0x80]);
    }
    return out;
}

// ---- OpenSSL helpers -------------------------------------------------------

// PBKDF2-HMAC-SHA1 with an explicit iteration count (1000 for WinZip AES).
bool pbkdf2_sha1(const std::string& password, const uint8_t* salt, int salt_len, int iterations,
                 int dk_len, uint8_t* out) {
    return PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()), salt, salt_len,
                             iterations, EVP_sha1(), dk_len, out) == 1;
}

// AES in ECB mode over whole blocks (16 bytes in -> 16 bytes out).
bool aes_ecb_block(const uint8_t* key, int key_bits, const uint8_t* in, size_t blocks, uint8_t* out) {
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return false;
    const EVP_CIPHER* cipher = key_bits == 128 ? EVP_aes_128_ecb()
                             : key_bits == 192 ? EVP_aes_192_ecb()
                                               : EVP_aes_256_ecb();
    bool ok = EVP_EncryptInit_ex(ctx, cipher, nullptr, key, nullptr) == 1;
    if (ok) ok = EVP_CIPHER_CTX_set_padding(ctx, 0) == 1;
    int outl = 0;
    if (ok) ok = EVP_EncryptUpdate(ctx, out, &outl, in, static_cast<int>(blocks * 16)) == 1 &&
                 static_cast<size_t>(outl) == blocks * 16;
    EVP_CIPHER_CTX_free(ctx);
    return ok;
}

// WinZip AES uses AES-CTR with a 128-bit little-endian counter starting at 1.
struct AesCtr {
    EVP_CIPHER_CTX* ctx = nullptr;
    uint8_t counter[16]{};
    uint8_t keystream[16]{};
    int key_bits = 256;
    size_t pos = 16;

    ~AesCtr() {
        if (ctx) EVP_CIPHER_CTX_free(ctx);
    }

    bool init(const uint8_t* key, int bits) {
        key_bits = bits;
        ctx = EVP_CIPHER_CTX_new();
        if (!ctx) return false;
        const EVP_CIPHER* cipher = bits == 128 ? EVP_aes_128_ecb()
                                 : bits == 192 ? EVP_aes_192_ecb()
                                               : EVP_aes_256_ecb();
        if (EVP_EncryptInit_ex(ctx, cipher, nullptr, key, nullptr) != 1) return false;
        EVP_CIPHER_CTX_set_padding(ctx, 0);
        std::memset(counter, 0, sizeof counter);
        counter[0] = 1;
        pos = 16;
        return true;
    }

    bool process(const uint8_t* in, size_t len, uint8_t* out) {
        while (len > 0) {
            if (pos == 16) {
                int outl = 0;
                if (EVP_EncryptUpdate(ctx, keystream, &outl, counter, 16) != 1 || outl != 16) return false;
                for (int i = 0; i < 16; ++i) {
                    if (++counter[i] != 0) break;
                }
                pos = 0;
            }
            size_t n = std::min<size_t>(len, 16 - pos);
            for (size_t i = 0; i < n; ++i) out[i] = in[i] ^ keystream[pos + i];
            pos += n;
            in += n;
            out += n;
            len -= n;
        }
        return true;
    }
};

// Incremental HMAC-SHA1 built on EVP_Digest (no deprecated HMAC API needed).
struct HmacSha1 {
    EVP_MD_CTX* inner = nullptr;
    uint8_t opad[64]{};

    HmacSha1() { inner = EVP_MD_CTX_new(); }
    ~HmacSha1() {
        if (inner) EVP_MD_CTX_free(inner);
    }

    bool init(const uint8_t* key, size_t key_len) {
        if (!inner) return false;
        uint8_t k[64]{};
        if (key_len > 64) {
            unsigned int l = 0;
            if (EVP_Digest(key, key_len, k, &l, EVP_sha1(), nullptr) != 1) return false;
        } else {
            std::memcpy(k, key, key_len);
        }
        uint8_t ipad[64];
        for (int i = 0; i < 64; ++i) {
            ipad[i] = static_cast<uint8_t>(k[i] ^ 0x36);
            opad[i] = static_cast<uint8_t>(k[i] ^ 0x5C);
        }
        return EVP_DigestInit_ex(inner, EVP_sha1(), nullptr) == 1 && EVP_DigestUpdate(inner, ipad, 64) == 1;
    }

    bool update(const uint8_t* data, size_t len) {
        return len == 0 || EVP_DigestUpdate(inner, data, len) == 1;
    }

    bool final(uint8_t out[20]) {
        unsigned int l = 0;
        uint8_t tmp[20];
        if (EVP_DigestFinal_ex(inner, tmp, &l) != 1 || l != 20) return false;
        EVP_MD_CTX* outer = EVP_MD_CTX_new();
        if (!outer) return false;
        bool ok = EVP_DigestInit_ex(outer, EVP_sha1(), nullptr) == 1 &&
                  EVP_DigestUpdate(outer, opad, 64) == 1 &&
                  EVP_DigestUpdate(outer, tmp, 20) == 1 &&
                  EVP_DigestFinal_ex(outer, out, &l) == 1 && l == 20;
        EVP_MD_CTX_free(outer);
        return ok;
    }
};

struct ZipCrypto {
    uint32_t k0 = 0x12345678;
    uint32_t k1 = 0x23456789;
    uint32_t k2 = 0x34567890;

    void update(uint8_t c) {
        k0 = crc_update(k0, c);
        k1 = (k1 + (k0 & 0xFF)) * 134775813u + 1u;
        k2 = crc_update(k2, static_cast<uint8_t>(k1 >> 24));
    }
    uint8_t keystream_byte() const {
        uint16_t t = static_cast<uint16_t>((k2 | 2) & 0xFFFF);
        return static_cast<uint8_t>((t * (t ^ 1)) >> 8);
    }
    uint8_t decrypt(uint8_t c) {
        uint8_t p = c ^ keystream_byte();
        update(p);
        return p;
    }
    uint8_t encrypt(uint8_t p) {
        uint8_t c = p ^ keystream_byte();
        update(p);
        return c;
    }
    void init(const std::string& password) {
        k0 = 0x12345678;
        k1 = 0x23456789;
        k2 = 0x34567890;
        for (unsigned char c : password) update(c);
    }
};

void random_bytes(uint8_t* out, size_t n) {
    if (RAND_bytes(out, static_cast<int>(n)) != 1) {
        // Extremely unlikely fallback; still unpredictable enough for per-entry salts.
        for (size_t i = 0; i < n; ++i) {
            out[i] = static_cast<uint8_t>((std::chrono::steady_clock::now().time_since_epoch().count() >> (i % 8)) ^ (i * 131));
        }
    }
}

struct InflateGuard {
    z_stream* zs;
    bool active;
    ~InflateGuard() { if (active) inflateEnd(zs); }
};

} // namespace

// ---- Entry helpers ---------------------------------------------------------

bool Entry::is_dir() const {
    if (!name.empty() && name.back() == '/') return true;
    if ((version_made >> 8) == 3) return (unix_mode() & 0170000) == 0040000;
    return false;
}

bool Entry::is_symlink() const {
    return (version_made >> 8) == 3 && (unix_mode() & 0170000) == 0120000;
}

uint32_t Entry::unix_mode() const { return (external_attrs >> 16) & 0xFFFF; }

bool looks_like_zip(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    uint8_t sig[4] = {0, 0, 0, 0};
    f.read(reinterpret_cast<char*>(sig), 4);
    if (f.gcount() < 4) return false;
    uint32_t s = rd32(sig);
    return s == kSigLocal || s == kSigEocd || s == 0x08074b50;
}

// ---- Central directory -----------------------------------------------------

Status read_directory(const std::string& archive_path, std::vector<Entry>& out, std::string& error) {
    out.clear();
    std::ifstream f(u8p(archive_path), std::ios::binary);
    if (!f) {
        error = "cannot open archive";
        return Status::IoError;
    }
    f.seekg(0, std::ios::end);
    std::streamoff end_off = f.tellg();
    if (end_off < 22) {
        error = "not a ZIP archive";
        return Status::Unsupported;
    }
    uint64_t fsize = static_cast<uint64_t>(end_off);
    uint64_t tail_len = std::min<uint64_t>(fsize, 65557);
    std::vector<uint8_t> tail(static_cast<size_t>(tail_len));
    f.seekg(static_cast<std::streamoff>(fsize - tail_len));
    if (!f.read(reinterpret_cast<char*>(tail.data()), static_cast<std::streamsize>(tail.size()))) {
        error = "cannot read archive";
        return Status::IoError;
    }
    size_t eocd_pos = std::string::npos;
    for (size_t i = tail.size() - 22 + 1; i-- > 0;) {
        if (rd32(&tail[i]) == kSigEocd) {
            uint16_t clen = rd16(&tail[i + 20]);
            if (i + 22 + clen <= tail.size()) {
                eocd_pos = i;
                break;
            }
        }
    }
    if (eocd_pos == std::string::npos) {
        error = "not a ZIP archive (missing end of central directory)";
        return Status::Unsupported;
    }
    const uint8_t* eo = &tail[eocd_pos];
    uint64_t total_entries = rd16(eo + 10);
    uint64_t cd_size = rd32(eo + 12);
    uint64_t cd_offset = rd32(eo + 16);
    uint64_t eocd_file_offset = (fsize - tail_len) + eocd_pos;

    if (total_entries == 0xFFFF || cd_size == 0xFFFFFFFF || cd_offset == 0xFFFFFFFF) {
        if (eocd_file_offset >= 20) {
            uint8_t loc[20];
            f.seekg(static_cast<std::streamoff>(eocd_file_offset - 20));
            if (f.read(reinterpret_cast<char*>(loc), 20) && rd32(loc) == kSigZip64Locator) {
                uint64_t z64_off = rd64(loc + 8);
                uint8_t z64[56];
                if (z64_off + 56 <= fsize) {
                    f.seekg(static_cast<std::streamoff>(z64_off));
                    if (f.read(reinterpret_cast<char*>(z64), 56) && rd32(z64) == kSigZip64Eocd) {
                        total_entries = rd64(z64 + 32);
                        cd_size = rd64(z64 + 40);
                        cd_offset = rd64(z64 + 48);
                    }
                }
            }
        }
    }
    if (cd_offset > fsize || cd_size > fsize - cd_offset || cd_size > (1ull << 31)) {
        error = "corrupt ZIP: central directory out of bounds";
        return Status::Corrupt;
    }
    std::vector<uint8_t> cd(static_cast<size_t>(cd_size));
    f.seekg(static_cast<std::streamoff>(cd_offset));
    if (cd_size > 0 && !f.read(reinterpret_cast<char*>(cd.data()), static_cast<std::streamsize>(cd.size()))) {
        error = "cannot read central directory";
        return Status::IoError;
    }

    size_t pos = 0;
    while (pos + 46 <= cd.size() && out.size() < total_entries) {
        const uint8_t* p = &cd[pos];
        if (rd32(p) != kSigCentral) {
            error = "corrupt ZIP: bad central directory entry";
            return Status::Corrupt;
        }
        Entry e;
        e.version_made = rd16(p + 4);
        e.version_needed = rd16(p + 6);
        e.flags = rd16(p + 8);
        e.method = rd16(p + 10);
        e.dos_time = rd16(p + 12);
        e.dos_date = rd16(p + 14);
        e.crc = rd32(p + 16);
        uint32_t comp32 = rd32(p + 20);
        uint32_t uncomp32 = rd32(p + 24);
        uint16_t nlen = rd16(p + 28);
        uint16_t elen = rd16(p + 30);
        uint16_t clen = rd16(p + 32);
        uint16_t disk_start = rd16(p + 34);
        e.external_attrs = rd32(p + 38);
        uint32_t local32 = rd32(p + 42);
        size_t rec_len = 46u + nlen + elen + clen;
        if (pos + rec_len > cd.size()) {
            error = "corrupt ZIP: truncated central directory entry";
            return Status::Corrupt;
        }
        e.name = decode_name(p + 46, nlen, (e.flags & 0x0800) != 0);
        const uint8_t* extra = p + 46 + nlen;
        uint64_t comp64 = comp32;
        uint64_t uncomp64 = uncomp32;
        uint64_t local64 = local32;
        uint16_t method_header = e.method;
        bool have_aes = false;
        size_t x = 0;
        while (x + 4 <= elen) {
            uint16_t id = rd16(extra + x);
            uint16_t sz = rd16(extra + x + 2);
            if (x + 4 + sz > elen) break;
            const uint8_t* q = extra + x + 4;
            if (id == 0x0001) {
                size_t y = 0;
                e.zip64 = true;
                if (uncomp32 == 0xFFFFFFFF && y + 8 <= sz) { uncomp64 = rd64(q + y); y += 8; }
                if (comp32 == 0xFFFFFFFF && y + 8 <= sz) { comp64 = rd64(q + y); y += 8; }
                if (local32 == 0xFFFFFFFF && y + 8 <= sz) { local64 = rd64(q + y); y += 8; }
            } else if (id == 0x9901 && sz >= 7) {
                e.aes_version = rd16(q);
                // vendor id at q+2 (0x4541 == "AE")
                e.aes_strength = q[4];
                e.method = rd16(q + 5);
                have_aes = true;
            }
            x += 4u + sz;
        }
        e.encrypted = (e.flags & 0x0001) != 0;
        if (method_header == 99) {
            if (!have_aes) {
                error = "unsupported ZIP: AES method without AES extra field";
                return Status::Unsupported;
            }
            e.aes = true;
            if (e.aes_strength < 1 || e.aes_strength > 3) {
                error = "unsupported ZIP: unknown AES strength";
                return Status::Unsupported;
            }
        }
        e.comp_size = comp64;
        e.uncomp_size = uncomp64;
        e.local_offset = local64;
        if (e.local_offset > fsize) {
            error = "corrupt ZIP: local header offset out of bounds";
            return Status::Corrupt;
        }
        (void)disk_start;
        out.push_back(std::move(e));
        pos += rec_len;
    }
    return Status::Ok;
}

// ---- Extraction of one entry -----------------------------------------------

Status extract_entry(const std::string& archive_path, const Entry& entry, const std::string& password,
                     const std::function<bool(const char*, size_t)>& sink, std::string& error) {
    if (entry.is_dir()) return Status::Ok;
    std::ifstream f(u8p(archive_path), std::ios::binary);
    if (!f) {
        error = "cannot open archive";
        return Status::IoError;
    }
    uint8_t lh[30];
    f.seekg(static_cast<std::streamoff>(entry.local_offset));
    if (!f.read(reinterpret_cast<char*>(lh), 30) || rd32(lh) != kSigLocal) {
        error = "corrupt ZIP: bad local file header";
        return Status::Corrupt;
    }
    uint16_t name_len = rd16(lh + 26);
    uint16_t extra_len = rd16(lh + 28);
    uint64_t data_offset = entry.local_offset + 30 + name_len + extra_len;
    f.seekg(static_cast<std::streamoff>(data_offset));
    if (!f) {
        error = "corrupt ZIP: data offset out of bounds";
        return Status::Corrupt;
    }

    const bool aes = entry.encrypted && entry.aes;
    const bool zc = entry.encrypted && !entry.aes;
    uint64_t remaining = entry.comp_size;
    uint64_t tag_len = 0;

    uint8_t aes_key[32]{};
    uint8_t mac_key[32]{};
    int key_bits = 0;
    std::unique_ptr<AesCtr> ctr;
    std::unique_ptr<HmacSha1> hmac;
    std::unique_ptr<ZipCrypto> zcipher;

    if (entry.encrypted) {
        if (password.empty()) {
            error = "Password required";
            return Status::BadPassword;
        }
        if (aes) {
            int salt_len = 0;
            if (entry.aes_strength == 1) { key_bits = 128; salt_len = 8; }
            else if (entry.aes_strength == 2) { key_bits = 192; salt_len = 12; }
            else { key_bits = 256; salt_len = 16; }
            int key_len = key_bits / 8;
            if (remaining < static_cast<uint64_t>(salt_len) + 2 + 10) {
                error = "corrupt ZIP: encrypted entry too short";
                return Status::Corrupt;
            }
            uint8_t salt[16]{};
            uint8_t verifier[2]{};
            f.read(reinterpret_cast<char*>(salt), salt_len);
            f.read(reinterpret_cast<char*>(verifier), 2);
            if (!f) {
                error = "truncated archive";
                return Status::Corrupt;
            }
            uint8_t dk[66]{};
            int dk_len = 2 * key_len + 2;
            if (!pbkdf2_sha1(password, salt, salt_len, 1000, dk_len, dk)) {
                error = "key derivation failed";
                return Status::IoError;
            }
            if (std::memcmp(verifier, dk + 2 * key_len, 2) != 0) {
                error = "Wrong password";
                return Status::BadPassword;
            }
            std::memcpy(aes_key, dk, static_cast<size_t>(key_len));
            std::memcpy(mac_key, dk + key_len, static_cast<size_t>(key_len));
            remaining -= static_cast<uint64_t>(salt_len) + 2;
            tag_len = 10;
            remaining -= tag_len;
            hmac = std::make_unique<HmacSha1>();
            if (!hmac->init(mac_key, static_cast<size_t>(key_len))) {
                error = "crypto init failed";
                return Status::IoError;
            }
            ctr = std::make_unique<AesCtr>();
            if (!ctr->init(aes_key, key_bits)) {
                error = "crypto init failed";
                return Status::IoError;
            }
        } else {
            if (remaining < 12) {
                error = "corrupt ZIP: encrypted entry too short";
                return Status::Corrupt;
            }
            uint8_t hdr[12];
            if (!f.read(reinterpret_cast<char*>(hdr), 12)) {
                error = "truncated archive";
                return Status::Corrupt;
            }
            zcipher = std::make_unique<ZipCrypto>();
            zcipher->init(password);
            for (int i = 0; i < 12; ++i) hdr[i] = zcipher->decrypt(hdr[i]);
            uint8_t check = (entry.flags & 0x0008) ? static_cast<uint8_t>(entry.dos_time >> 8)
                                                   : static_cast<uint8_t>(entry.crc >> 24);
            if (hdr[11] != check) {
                error = "Wrong password";
                return Status::BadPassword;
            }
            remaining -= 12;
        }
    }

    const bool use_inflate = (entry.method == 8);
    if (entry.method != 0 && entry.method != 8) {
        error = "unsupported ZIP compression method " + std::to_string(entry.method) +
                " (only store and deflate are supported for encrypted archives)";
        return Status::Unsupported;
    }
    z_stream zs{};
    bool zs_ready = false;
    if (use_inflate) {
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
            error = "zlib init failed";
            return Status::IoError;
        }
        zs_ready = true;
    }
    InflateGuard zguard{&zs, use_inflate};
    (void)zs_ready;

    uint64_t produced = 0;
    uint32_t crc = static_cast<uint32_t>(crc32(0L, Z_NULL, 0));
    bool cancelled = false;
    bool stream_end = !use_inflate;
    bool data_error = false;

    auto emit_out = [&](const uint8_t* p, size_t n) -> bool {
        crc = static_cast<uint32_t>(crc32(crc, p, static_cast<uInt>(n)));
        produced += n;
        return sink(reinterpret_cast<const char*>(p), n);
    };

    std::vector<uint8_t> outbuf(64 * 1024);
    auto feed_plain = [&](const uint8_t* data, size_t n) -> bool {
        if (!use_inflate) return emit_out(data, n);
        zs.next_in = const_cast<Bytef*>(data);
        zs.avail_in = static_cast<uInt>(n);
        while (zs.avail_in > 0 && !stream_end) {
            zs.next_out = outbuf.data();
            zs.avail_out = static_cast<uInt>(outbuf.size());
            int zr = inflate(&zs, Z_NO_FLUSH);
            if (zr != Z_OK && zr != Z_STREAM_END) {
                data_error = true;
                return false;
            }
            size_t have = outbuf.size() - zs.avail_out;
            if (have > 0 && !emit_out(outbuf.data(), have)) {
                cancelled = true;
                return false;
            }
            if (zr == Z_STREAM_END) {
                stream_end = true;
                break;
            }
            if (zr == Z_BUF_ERROR && have == 0) break;
        }
        return true;
    };

    std::vector<uint8_t> inbuf(64 * 1024);
    uint64_t left = remaining;
    while (left > 0) {
        size_t want = static_cast<size_t>(std::min<uint64_t>(inbuf.size(), left));
        f.read(reinterpret_cast<char*>(inbuf.data()), static_cast<std::streamsize>(want));
        if (static_cast<size_t>(f.gcount()) != want) {
            error = "truncated archive";
            return Status::Corrupt;
        }
        left -= want;
        if (aes) {
            if (!hmac->update(inbuf.data(), want)) {
                error = "crypto failure";
                return Status::IoError;
            }
            if (!ctr->process(inbuf.data(), want, inbuf.data())) {
                error = "crypto failure";
                return Status::IoError;
            }
        } else if (zc) {
            for (size_t i = 0; i < want; ++i) inbuf[i] = zcipher->decrypt(inbuf[i]);
        }
        if (!feed_plain(inbuf.data(), want)) {
            if (cancelled) return Status::Cancelled;
            error = data_error ? "corrupt deflate stream" : "extraction failed";
            return Status::Corrupt;
        }
    }
    if (use_inflate && !stream_end) {
        error = "truncated deflate stream";
        return Status::Corrupt;
    }
    if (aes) {
        uint8_t tag[10];
        if (!f.read(reinterpret_cast<char*>(tag), 10)) {
            error = "truncated archive";
            return Status::Corrupt;
        }
        uint8_t digest[20];
        if (!hmac->final(digest)) {
            error = "crypto failure";
            return Status::IoError;
        }
        uint8_t diff = 0;
        for (int i = 0; i < 10; ++i) diff |= static_cast<uint8_t>(tag[i] ^ digest[i]);
        if (diff != 0) {
            error = "Wrong password or corrupt data (AES authentication failed)";
            return Status::BadPassword;
        }
    }
    if (produced != entry.uncomp_size) {
        error = "corrupt ZIP: uncompressed size mismatch";
        return Status::Corrupt;
    }
    if (!(aes && entry.aes_version == 2 && entry.crc == 0)) {
        if (crc != entry.crc) {
            error = "corrupt ZIP: CRC mismatch";
            return Status::Corrupt;
        }
    }
    return Status::Ok;
}

// ---- Dates -----------------------------------------------------------------

int64_t dos_to_unix(uint16_t dos_date, uint16_t dos_time) {
    std::tm tm{};
    tm.tm_year = ((dos_date >> 9) & 0x7F) + 80;
    tm.tm_mon = ((dos_date >> 5) & 0x0F) - 1;
    tm.tm_mday = dos_date & 0x1F;
    tm.tm_hour = (dos_time >> 11) & 0x1F;
    tm.tm_min = (dos_time >> 5) & 0x3F;
    tm.tm_sec = (dos_time & 0x1F) * 2;
    tm.tm_isdst = -1;
    std::time_t t = std::mktime(&tm);
    return t == static_cast<std::time_t>(-1) ? 0 : static_cast<int64_t>(t);
}

void unix_to_dos(int64_t unix_time, uint16_t& dos_date, uint16_t& dos_time) {
    std::time_t tt = static_cast<std::time_t>(unix_time);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    int year = tm.tm_year + 1900;
    if (year < 1980) {
        dos_date = static_cast<uint16_t>((1 << 5) | 1);
        dos_time = 0;
        return;
    }
    if (year > 2107) year = 2107;
    dos_date = static_cast<uint16_t>(((year - 1980) << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday);
    dos_time = static_cast<uint16_t>((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2));
}

// ---- Creation --------------------------------------------------------------

namespace {

struct CentralRecord {
    std::string name;
    uint16_t flags = 0;
    uint16_t method_field = 0;
    uint16_t dos_time = 0;
    uint16_t dos_date = 0;
    uint32_t crc_field = 0;
    uint64_t payload_size = 0;
    uint64_t uncomp_size = 0;
    uint64_t local_offset = 0;
    uint32_t external_attrs = 0;
    std::vector<uint8_t> extra; // central extra (AES + Zip64)
    bool zip64 = false;
};

bool write_all(std::ofstream& out, const void* data, size_t n) {
    if (n == 0) return true;
    out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(n));
    return out.good();
}

bool copy_stream(std::ifstream& in, std::ofstream& out, uint64_t bytes, std::string& error) {
    std::vector<char> buf(64 * 1024);
    uint64_t left = bytes;
    while (left > 0) {
        size_t want = static_cast<size_t>(std::min<uint64_t>(buf.size(), left));
        in.read(buf.data(), static_cast<std::streamsize>(want));
        if (static_cast<size_t>(in.gcount()) != want) {
            error = "error reading staged entry data";
            return false;
        }
        if (!out.write(buf.data(), static_cast<std::streamsize>(want))) {
            error = "error writing archive";
            return false;
        }
        left -= want;
    }
    return true;
}

} // namespace

Status create_zip(const CreateParams& params, const std::vector<CreateItem>& items,
                  const CreateProgress& progress, std::string& error) {
    if (params.crypto != Crypto::None && params.password.empty()) {
        error = "password required for encryption";
        return Status::BadPassword;
    }
    std::ofstream out(u8p(params.tmp_path), std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "cannot create output file";
        return Status::IoError;
    }
    const std::string entry_tmp = params.tmp_path + ".entry";
    uint64_t offset = 0;
    uint64_t total_bytes = 0;
    for (const auto& it : items) {
        if (!it.is_dir) total_bytes += it.size;
    }
    uint64_t done_bytes = 0;
    std::vector<CentralRecord> records;
    records.reserve(items.size());
    bool any_zip64 = false;
    const int level = std::clamp(params.level, 0, 9);

    auto cleanup = [&]() {
        out.close();
        std::error_code ec;
        std::remove(entry_tmp.c_str());
    };

    std::vector<uint8_t> buf(64 * 1024);
    std::vector<uint8_t> obuf(64 * 1024);

    for (const auto& item : items) {
        std::string name = item.name;
        for (char& c : name) {
            if (c == '\\') c = '/';
        }
        if (item.is_dir && (name.empty() || name.back() != '/')) name += '/';

        CentralRecord rec;
        rec.name = name;
        rec.dos_date = 0;
        rec.dos_time = 0;
        unix_to_dos(item.mtime, rec.dos_date, rec.dos_time);
        rec.local_offset = offset;

        bool compress = false;
        std::string mem_data;
        std::ifstream src;
        uint64_t declared = 0;
        bool have_source = false;

        if (!item.is_dir) {
            if (item.is_symlink) {
                mem_data = item.link_target;
                compress = false;
                have_source = true;
                declared = mem_data.size();
            } else if (item.synthetic) {
                mem_data = item.data;
                compress = level > 0 && mem_data.size() > 128;
                have_source = true;
                declared = mem_data.size();
            } else {
                src.open(u8p(item.source), std::ios::binary);
                if (!src) {
                    error = "cannot open: " + item.source;
                    cleanup();
                    return Status::IoError;
                }
                compress = level > 0;
                have_source = true;
                declared = item.size;
            }
        }

        // Stage compressed payload to entry_tmp (or leave empty for dirs).
        uint64_t uncomp = 0;
        uint64_t comp = 0;
        uint32_t crc = static_cast<uint32_t>(crc32(0L, Z_NULL, 0));
        uint16_t method = 0;

        if (have_source) {
            std::ofstream stage(u8p(entry_tmp), std::ios::binary | std::ios::trunc);
            if (!stage) {
                error = "cannot create temporary file";
                cleanup();
                return Status::IoError;
            }
            bool source_is_mem = item.is_symlink || item.synthetic;
            method = compress ? 8 : 0;
            z_stream zs{};
            bool zs_ready = false;
            if (compress) {
                if (deflateInit2(&zs, level, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
                    error = "zlib init failed";
                    cleanup();
                    return Status::IoError;
                }
                zs_ready = true;
            }
            auto drain = [&](const uint8_t* in_data, size_t in_len) -> int {
                if (!compress) {
                    if (!write_all(stage, in_data, in_len)) return -1;
                    comp += in_len;
                    return 0;
                }
                zs.next_in = const_cast<Bytef*>(in_data);
                zs.avail_in = static_cast<uInt>(in_len);
                while (zs.avail_in > 0) {
                    zs.next_out = obuf.data();
                    zs.avail_out = static_cast<uInt>(obuf.size());
                    int zr = deflate(&zs, Z_NO_FLUSH);
                    if (zr == Z_STREAM_ERROR) return -2;
                    size_t have = obuf.size() - zs.avail_out;
                    if (have > 0) {
                        if (!write_all(stage, obuf.data(), have)) return -1;
                        comp += have;
                    }
                }
                return 0;
            };
            bool cancelled = false;
            bool io_fail = false;
            if (source_is_mem) {
                size_t pos = 0;
                while (pos < mem_data.size()) {
                    size_t n = std::min<size_t>(buf.size(), mem_data.size() - pos);
                    uint32_t c = static_cast<uint32_t>(crc32(crc, reinterpret_cast<const Bytef*>(mem_data.data() + pos), static_cast<uInt>(n)));
                    crc = c;
                    uncomp += n;
                    done_bytes += n;
                    if (drain(reinterpret_cast<const uint8_t*>(mem_data.data() + pos), n) != 0) {
                        io_fail = true;
                        break;
                    }
                    pos += n;
                    if (progress && !progress(done_bytes, total_bytes, name)) {
                        cancelled = true;
                        break;
                    }
                }
            } else {
                uint64_t read_total = 0;
                while (true) {
                    src.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
                    std::streamsize got = src.gcount();
                    if (got > 0) {
                        crc = static_cast<uint32_t>(crc32(crc, buf.data(), static_cast<uInt>(got)));
                        uncomp += static_cast<uint64_t>(got);
                        read_total += static_cast<uint64_t>(got);
                        done_bytes += static_cast<uint64_t>(got);
                        if (drain(buf.data(), static_cast<size_t>(got)) != 0) {
                            io_fail = true;
                            break;
                        }
                        if (progress && !progress(done_bytes, total_bytes, name)) {
                            cancelled = true;
                            break;
                        }
                    }
                    if (!src && !src.eof()) {
                        error = "read error: " + item.source;
                        io_fail = true;
                        break;
                    }
                    if (src.eof()) break;
                }
                if (!io_fail && !cancelled && declared > 0 && read_total == 0 && uncomp == 0) {
                    // empty file is fine; nothing special needed
                }
            }
            if (compress) {
                if (!cancelled && !io_fail) {
                    // Flush deflate.
                    zs.next_in = nullptr;
                    zs.avail_in = 0;
                    while (true) {
                        zs.next_out = obuf.data();
                        zs.avail_out = static_cast<uInt>(obuf.size());
                        int zr = deflate(&zs, Z_FINISH);
                        size_t have = obuf.size() - zs.avail_out;
                        if (have > 0) {
                            if (!write_all(stage, obuf.data(), have)) {
                                io_fail = true;
                                break;
                            }
                            comp += have;
                        }
                        if (zr == Z_STREAM_END) break;
                        if (zr != Z_OK) {
                            io_fail = true;
                            break;
                        }
                    }
                }
                deflateEnd(&zs);
                zs_ready = false;
            }
            (void)zs_ready;
            stage.close();
            if (!stage) io_fail = true;
            if (cancelled) {
                cleanup();
                error = "Cancelled";
                return Status::Cancelled;
            }
            if (io_fail) {
                if (error.empty()) error = "error writing temporary entry data";
                cleanup();
                return Status::IoError;
            }
        }

        // Encryption parameters for this entry (directories carry no data and
        // stay unencrypted, matching WinZip/7-Zip behaviour).
        const bool enc = params.crypto != Crypto::None && !item.is_dir;
        const bool aes = params.crypto == Crypto::Aes256;
        const bool zc = params.crypto == Crypto::ZipCrypto;
        uint16_t flags = 0x0800; // UTF-8 names
        if (enc) flags |= 0x0001;
        uint16_t method_field = aes ? 99 : method;
        uint32_t crc_field = aes ? 0 : crc;
        uint64_t payload_size = comp;
        if (aes) payload_size = 16 + 2 + comp + 10;
        else if (zc) payload_size = 12 + comp;

        rec.flags = flags;
        rec.method_field = method_field;
        rec.crc_field = crc_field;
        rec.payload_size = payload_size;
        rec.uncomp_size = uncomp;

        uint32_t unix_mode;
        uint32_t dos_attr = 0;
        if (item.is_dir) {
            unix_mode = 0040000u | (item.mode & 0777u);
            dos_attr = 0x10;
        } else if (item.is_symlink) {
            unix_mode = 0120000u | 0777u;
        } else {
            unix_mode = 0100000u | (item.mode & 0777u);
        }
        rec.external_attrs = (unix_mode << 16) | dos_attr;

        bool comp_big = payload_size > 0xFFFFFFFFull;
        bool uncomp_big = uncomp > 0xFFFFFFFFull;
        bool off_big = rec.local_offset > 0xFFFFFFFFull;
        rec.zip64 = comp_big || uncomp_big || off_big;
        if (rec.zip64) any_zip64 = true;

        // Extras.
        std::vector<uint8_t> aes_extra;
        if (aes) {
            put16(aes_extra, 0x9901);
            put16(aes_extra, 7);
            put16(aes_extra, 2);      // AE-2
            put16(aes_extra, 0x4541); // "AE"
            aes_extra.push_back(3);   // AES-256
            put16(aes_extra, method);
        }
        std::vector<uint8_t> local_extra = aes_extra;
        if (comp_big || uncomp_big) {
            put16(local_extra, 0x0001);
            put16(local_extra, 16);
            put64(local_extra, uncomp);
            put64(local_extra, payload_size);
        }
        rec.extra = aes_extra;
        if (rec.zip64) {
            size_t fields = (size_t)(uncomp_big ? 8 : 0) + (comp_big ? 8 : 0) + (off_big ? 8 : 0);
            put16(rec.extra, 0x0001);
            put16(rec.extra, static_cast<uint16_t>(fields));
            if (uncomp_big) put64(rec.extra, uncomp);
            if (comp_big) put64(rec.extra, payload_size);
            if (off_big) put64(rec.extra, rec.local_offset);
        }

        uint16_t version_needed = aes ? 51 : 20;
        std::vector<uint8_t> lh;
        put32(lh, kSigLocal);
        put16(lh, version_needed);
        put16(lh, flags);
        put16(lh, method_field);
        put16(lh, rec.dos_time);
        put16(lh, rec.dos_date);
        put32(lh, crc_field);
        put32(lh, comp_big ? 0xFFFFFFFFu : static_cast<uint32_t>(payload_size));
        put32(lh, uncomp_big ? 0xFFFFFFFFu : static_cast<uint32_t>(uncomp));
        put16(lh, static_cast<uint16_t>(name.size()));
        put16(lh, static_cast<uint16_t>(local_extra.size()));
        if (!write_all(out, lh.data(), lh.size()) || !write_all(out, name.data(), name.size()) ||
            !write_all(out, local_extra.data(), local_extra.size())) {
            error = "error writing archive";
            cleanup();
            return Status::IoError;
        }
        offset += lh.size() + name.size() + local_extra.size();

        // Write payload.
        if (!have_source) {
            // Directory: nothing.
        } else if (!enc) {
            if (comp > 0) {
                std::ifstream staged(u8p(entry_tmp), std::ios::binary);
                if (!staged || !copy_stream(staged, out, comp, error)) {
                    if (error.empty()) error = "cannot read staged entry data";
                    cleanup();
                    return Status::IoError;
                }
                offset += comp;
            }
        } else {
            std::ifstream staged(u8p(entry_tmp), std::ios::binary);
            if (comp > 0 && !staged) {
                error = "cannot read staged entry data";
                cleanup();
                return Status::IoError;
            }
            if (aes) {
                uint8_t salt[16];
                random_bytes(salt, 16);
                uint8_t dk[66];
                if (!pbkdf2_sha1(params.password, salt, 16, 1000, 66, dk)) {
                    error = "key derivation failed";
                    cleanup();
                    return Status::IoError;
                }
                HmacSha1 hm;
                AesCtr ctr;
                if (!hm.init(dk + 32, 32) || !ctr.init(dk, 256)) {
                    error = "crypto init failed";
                    cleanup();
                    return Status::IoError;
                }
                if (!write_all(out, salt, 16) || !write_all(out, dk + 64, 2)) {
                    error = "error writing archive";
                    cleanup();
                    return Status::IoError;
                }
                offset += 18;
                uint64_t left = comp;
                while (left > 0) {
                    size_t want = static_cast<size_t>(std::min<uint64_t>(buf.size(), left));
                    staged.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(want));
                    if (static_cast<size_t>(staged.gcount()) != want) {
                        error = "error reading staged entry data";
                        cleanup();
                        return Status::IoError;
                    }
                    if (!ctr.process(buf.data(), want, buf.data()) || !hm.update(buf.data(), want)) {
                        error = "crypto failure";
                        cleanup();
                        return Status::IoError;
                    }
                    if (!write_all(out, buf.data(), want)) {
                        error = "error writing archive";
                        cleanup();
                        return Status::IoError;
                    }
                    left -= want;
                }
                uint8_t digest[20];
                if (!hm.final(digest)) {
                    error = "crypto failure";
                    cleanup();
                    return Status::IoError;
                }
                if (!write_all(out, digest, 10)) {
                    error = "error writing archive";
                    cleanup();
                    return Status::IoError;
                }
                offset += comp + 10;
            } else {
                ZipCrypto cipher;
                cipher.init(params.password);
                uint8_t header[12];
                random_bytes(header, 11);
                header[11] = static_cast<uint8_t>(crc >> 24);
                for (int i = 0; i < 12; ++i) header[i] = cipher.encrypt(header[i]);
                if (!write_all(out, header, 12)) {
                    error = "error writing archive";
                    cleanup();
                    return Status::IoError;
                }
                offset += 12;
                uint64_t left = comp;
                while (left > 0) {
                    size_t want = static_cast<size_t>(std::min<uint64_t>(buf.size(), left));
                    staged.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(want));
                    if (static_cast<size_t>(staged.gcount()) != want) {
                        error = "error reading staged entry data";
                        cleanup();
                        return Status::IoError;
                    }
                    for (size_t i = 0; i < want; ++i) buf[i] = cipher.encrypt(buf[i]);
                    if (!write_all(out, buf.data(), want)) {
                        error = "error writing archive";
                        cleanup();
                        return Status::IoError;
                    }
                    left -= want;
                }
                offset += comp;
            }
        }
        records.push_back(std::move(rec));
        if (progress) {
            if (!progress(done_bytes, total_bytes, name)) {
                cleanup();
                error = "Cancelled";
                return Status::Cancelled;
            }
        }
    }

    // Central directory.
    uint64_t cd_offset = offset;
    for (const auto& rec : records) {
        std::vector<uint8_t> ch;
        put32(ch, kSigCentral);
        put16(ch, static_cast<uint16_t>((3 << 8) | 51)); // made by: Unix, spec 5.1
        put16(ch, rec.method_field == 99 ? 51 : 20);
        put16(ch, rec.flags);
        put16(ch, rec.method_field);
        put16(ch, rec.dos_time);
        put16(ch, rec.dos_date);
        put32(ch, rec.crc_field);
        put32(ch, rec.payload_size > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(rec.payload_size));
        put32(ch, rec.uncomp_size > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(rec.uncomp_size));
        put16(ch, static_cast<uint16_t>(rec.name.size()));
        put16(ch, static_cast<uint16_t>(rec.extra.size()));
        put16(ch, 0); // comment
        put16(ch, 0); // disk
        put16(ch, 0); // internal attrs
        put32(ch, rec.external_attrs);
        put32(ch, rec.local_offset > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(rec.local_offset));
        if (!write_all(out, ch.data(), ch.size()) || !write_all(out, rec.name.data(), rec.name.size()) ||
            !write_all(out, rec.extra.data(), rec.extra.size())) {
            error = "error writing central directory";
            cleanup();
            return Status::IoError;
        }
        offset += ch.size() + rec.name.size() + rec.extra.size();
    }
    uint64_t cd_size = offset - cd_offset;
    uint64_t n_entries = records.size();

    bool need64 = any_zip64 || n_entries > 0xFFFF || cd_size > 0xFFFFFFFFull || cd_offset > 0xFFFFFFFFull;
    if (need64) {
        uint64_t z64_off = offset;
        std::vector<uint8_t> z;
        put32(z, kSigZip64Eocd);
        put64(z, 44);
        put16(z, static_cast<uint16_t>((3 << 8) | 45));
        put16(z, 45);
        put32(z, 0);
        put32(z, 0);
        put64(z, n_entries);
        put64(z, n_entries);
        put64(z, cd_size);
        put64(z, cd_offset);
        put32(z, kSigZip64Locator);
        put32(z, 0);
        put64(z, z64_off);
        put32(z, 1);
        if (!write_all(out, z.data(), z.size())) {
            error = "error writing archive";
            cleanup();
            return Status::IoError;
        }
        offset += z.size();
    }
    std::vector<uint8_t> eo;
    put32(eo, kSigEocd);
    put16(eo, 0);
    put16(eo, 0);
    put16(eo, static_cast<uint16_t>(std::min<uint64_t>(n_entries, 0xFFFF)));
    put16(eo, static_cast<uint16_t>(std::min<uint64_t>(n_entries, 0xFFFF)));
    put32(eo, static_cast<uint32_t>(std::min<uint64_t>(cd_size, 0xFFFFFFFFull)));
    put32(eo, static_cast<uint32_t>(std::min<uint64_t>(cd_offset, 0xFFFFFFFFull)));
    put16(eo, 0);
    if (!write_all(out, eo.data(), eo.size())) {
        error = "error writing archive";
        cleanup();
        return Status::IoError;
    }
    out.flush();
    if (!out.good()) {
        error = "error writing archive";
        cleanup();
        return Status::IoError;
    }
    cleanup();
    return Status::Ok;
}

bool aes_self_test() {
    // RFC 6070 PBKDF2-HMAC-SHA1 vector: P="password", S="salt", c=2, dkLen=20.
    static const uint8_t expected_pbkdf2[20] = {0xea, 0x6c, 0x01, 0x4d, 0xc7, 0x2d, 0x6f, 0x8c, 0xcd, 0x1e,
                                                0xd9, 0x2a, 0xce, 0x1d, 0x41, 0xf0, 0xd8, 0xde, 0x89, 0x57};
    uint8_t out[20];
    if (!pbkdf2_sha1("password", reinterpret_cast<const uint8_t*>("salt"), 4, 2, 20, out)) return false;
    if (std::memcmp(out, expected_pbkdf2, 20) != 0) return false;
    // FIPS-197 AES-256 vector.
    uint8_t key[32];
    for (int i = 0; i < 32; ++i) key[i] = static_cast<uint8_t>(i);
    const uint8_t pt[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                            0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
    const uint8_t ct[16] = {0x8e, 0xa2, 0xb7, 0xca, 0x51, 0x67, 0x45, 0xbf,
                            0xea, 0xfc, 0x49, 0x90, 0x4b, 0x49, 0x60, 0x89};
    uint8_t enc[16];
    if (!aes_ecb_block(key, 256, pt, 1, enc)) return false;
    return std::memcmp(enc, ct, 16) == 0;
}

} // namespace freerar::zipengine
