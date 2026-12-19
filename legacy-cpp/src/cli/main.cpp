// FreeRAR CLI — friendly cross-platform archive tool
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../core/freerar.h"

#include <archive.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <clocale>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <conio.h>
#include <io.h>
#define FREERAR_ISATTY(fd) _isatty(_fileno(fd))
#else
#include <termios.h>
#include <unistd.h>
#define FREERAR_ISATTY(fd) isatty(fd)
#endif

namespace {

std::atomic<bool> g_interrupted{false};
bool g_quiet = false;
bool g_verbose = false;

void on_sigint(int) {
    g_interrupted.store(true);
}

bool stdin_is_tty() { return FREERAR_ISATTY(fileno(stdin)) != 0; }
bool stderr_is_tty() { return FREERAR_ISATTY(fileno(stderr)) != 0; }

int exit_code(freerar::ErrorCode code) { return static_cast<int>(code); }

void print_version() {
    std::printf("FreeRAR %s (libarchive %s)\n", freerar::kVersion, ARCHIVE_VERSION_ONLY_STRING);
}

void print_usage(FILE* out) {
    std::fputs(
        "FreeRAR — friendly archive tool\n"
        "\n"
        "Usage:\n"
        "  freerar c [options] <archive> <input>...   create an archive\n"
        "  freerar x [options] <archive> [pattern...] extract files\n"
        "  freerar l [options] <archive>              list contents\n"
        "  freerar t [options] <archive>              test archive integrity\n"
        "  freerar i [options] <archive>              show archive info\n"
        "  freerar convert [options] <src> <dest>     convert between formats\n"
        "  freerar formats [--json]                   list supported formats\n"
        "  freerar --help | --version\n"
        "\n"
        "Create options:\n"
        "  -f, --format FMT     7z (default), zip, jar, tar, tar.gz, tar.xz, tar.bz2,\n"
        "                       tar.zst, tar.lz4, gz, bz2, xz, zst, lz4, cpio, ar, iso, xar\n"
        "  -0 ... -9             compression level (0 = store, default 5)\n"
        "      --exclude PAT     skip matching paths (repeatable, glob)\n"
        "  -L, --dereference     follow symlinks when adding\n"
        "  -p                    prompt for a password (no echo); encrypts ZIP/JAR (AES-256)\n"
        "      --password PASS   password on the command line (visible in process list)\n"
        "      --password-file F read password from the first line of file F\n"
        "      --zipcrypto       use legacy ZipCrypto instead of AES-256 (weaker)\n"
        "\n"
        "Extract options:\n"
        "  -C, --directory DIR   destination directory (default: current)\n"
        "  -o, --overwrite M     ask, overwrite, skip, rename (default: ask)\n"
        "      --no-symlinks     do not create symlink entries\n"
        "      --no-permissions  do not restore permissions\n"
        "      --no-times        do not restore modification times\n"
        "  -p                    prompt for password of an encrypted ZIP/JAR\n"
        "      --password PASS   password on the command line\n"
        "      --password-file F read password from the first line of file F\n"
        "      --max-entries N   safe extraction: maximum number of entries\n"
        "      --max-total-size S  safe extraction: maximum total uncompressed size (e.g. 2G)\n"
        "      --max-file-size S safe extraction: maximum size of one entry (e.g. 500M)\n"
        "\n"
        "List / info options:\n"
        "  -s, --short           names only\n"
        "      --json            machine-readable JSON output\n"
        "\n"
        "Convert options:\n"
        "  -f FMT, -0...-9, --password/--password-file (source), --new-password/--new-password-file\n"
        "  (destination), --zipcrypto, --exclude PAT\n"
        "\n"
        "General:\n"
        "  -q, --quiet           suppress progress output\n"
        "  -v, --verbose         extra detail\n"
        "  -h, --help            show this help\n"
        "  -V, --version         show version\n"
        "\n"
        "Exit codes: 0 ok, 1 general error, 2 usage, 3 unsupported format/method,\n"
        "            4 corrupt archive, 5 password required/wrong, 6 blocked by safety limit.\n"
        "\n"
        "Formats are detected by content when reading (zip, jar, 7z, rar, rar5, tar, gz,\n"
        "xz, bz2, zst, lz4, lzma, iso, cab, xar, cpio, ar/deb, rpm, lha, ...).\n",
        out);
}

struct ProgressPrinter {
    bool enabled = true;
    bool tty = false;
    bool quiet = false;
    bool verbose = false;
    bool drawn = false;
    std::chrono::steady_clock::time_point last{};

    void on_progress(const freerar::Progress& p) {
        if (quiet || !enabled) return;
        auto now = std::chrono::steady_clock::now();
        if (tty) {
            if (now - last < std::chrono::milliseconds(80)) return;
            last = now;
            int pct = 0;
            if (p.bytes_total > 0) {
                pct = static_cast<int>(std::min<uint64_t>(100, p.bytes_done * 100 / p.bytes_total));
            } else if (p.entry_count > 0) {
                pct = static_cast<int>(std::min(100, p.entry_index * 100 / p.entry_count));
            }
            std::string name = p.current.size() > 44 ? "..." + p.current.substr(p.current.size() - 41) : p.current;
            std::fprintf(stderr, "\r\033[K[%3d%%] %s", pct, name.c_str());
            std::fflush(stderr);
            drawn = true;
        } else if (verbose) {
            if (now - last < std::chrono::milliseconds(250)) return;
            last = now;
            std::fprintf(stderr, "  %s\n", p.current.c_str());
        }
    }

    void finish() {
        if (drawn) {
            std::fprintf(stderr, "\r\033[K");
            std::fflush(stderr);
            drawn = false;
        }
    }
};

// Reads a password from the terminal without echoing it.
std::string read_password_interactive(const char* prompt) {
    std::fprintf(stderr, "%s", prompt);
    std::fflush(stderr);
    std::string pw;
#ifdef _WIN32
    int c;
    while ((c = _getch()) != '\r' && c != '\n') {
        if (c == 3) {
            std::fprintf(stderr, "\n");
            std::exit(130);
        }
        if (c == 8) {
            if (!pw.empty()) pw.pop_back();
        } else if (c >= 32 && c < 127) {
            pw += static_cast<char>(c);
        }
    }
#else
    struct termios oldt {};
    bool changed = tcgetattr(STDIN_FILENO, &oldt) == 0;
    if (changed) {
        struct termios newt = oldt;
        newt.c_lflag &= static_cast<tcflag_t>(~ECHO);
        tcsetattr(STDIN_FILENO, TCSANOW, &newt);
    }
    int ch;
    while ((ch = std::fgetc(stdin)) != '\n' && ch != EOF) {
        if (ch != '\r') pw += static_cast<char>(ch);
    }
    if (changed) tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
#endif
    std::fprintf(stderr, "\n");
    return pw;
}

bool read_password_file(const std::string& path, std::string& out, std::string& err) {
    std::ifstream f(path);
    if (!f) {
        err = "cannot read password file: " + path;
        return false;
    }
    if (!std::getline(f, out)) out.clear();
    while (!out.empty() && (out.back() == '\r' || out.back() == '\n')) out.pop_back();
    return true;
}

bool parse_size(const std::string& text, uint64_t& out) {
    if (text.empty()) return false;
    std::string s = text;
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    if (s.empty()) return false;
    size_t idx = 0;
    while (idx < s.size() && std::isdigit(static_cast<unsigned char>(s[idx]))) ++idx;
    if (idx == 0) return false;
    uint64_t value = 0;
    try {
        value = static_cast<uint64_t>(std::stoull(s.substr(0, idx)));
    } catch (...) {
        return false;
    }
    std::string suf = s.substr(idx);
    for (char& c : suf) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    uint64_t mult = 1;
    if (suf == "" || suf == "b") mult = 1;
    else if (suf == "k" || suf == "kb" || suf == "kib") mult = 1024ull;
    else if (suf == "m" || suf == "mb" || suf == "mib") mult = 1024ull * 1024;
    else if (suf == "g" || suf == "gb" || suf == "gib") mult = 1024ull * 1024 * 1024;
    else if (suf == "t" || suf == "tb" || suf == "tib") mult = 1024ull * 1024 * 1024 * 1024;
    else return false;
    if (value > UINT64_MAX / mult) return false;
    out = value * mult;
    return true;
}

std::string json_escape(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\b': o += "\\b"; break;
            case '\f': o += "\\f"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", c);
                    o += b;
                } else {
                    o += static_cast<char>(c);
                }
        }
    }
    o += "\"";
    return o;
}

int cmd_create(int argc, char** argv) {
    freerar::CreateOptions opts;
    bool format_set = false;
    bool want_prompt_pw = false;
    std::string password_file;
    std::vector<std::string> positional;
    for (int i = 0; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--") {
            for (int j = i + 1; j < argc; ++j) positional.push_back(argv[j]);
            break;
        }
        if (a == "-f" || a == "--format") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "freerar: %s needs a format (see 'freerar formats')\n", a.c_str());
                return 2;
            }
            if (!freerar::parse_format(argv[++i], opts.format)) {
                std::fprintf(stderr, "freerar: unknown format '%s' (see 'freerar formats')\n", argv[i]);
                return 2;
            }
            format_set = true;
        } else if (a.size() == 2 && a[0] == '-' && a[1] >= '0' && a[1] <= '9') {
            opts.level = a[1] - '0';
        } else if (a == "-L" || a == "--dereference") {
            opts.follow_symlinks = true;
        } else if (a == "--exclude") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "freerar: --exclude needs a pattern\n");
                return 2;
            }
            opts.excludes.push_back(argv[++i]);
        } else if (a == "-p") {
            want_prompt_pw = true;
        } else if (a == "--password") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "freerar: --password needs a value\n");
                return 2;
            }
            opts.password = argv[++i];
        } else if (a == "--password-file") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "freerar: --password-file needs a file\n");
                return 2;
            }
            password_file = argv[++i];
        } else if (a == "--zipcrypto") {
            opts.use_zipcrypto = true;
        } else if (a == "-h" || a == "--help") {
            print_usage(stdout);
            return 0;
        } else if (a.size() > 1 && a[0] == '-') {
            std::fprintf(stderr, "freerar: unknown create option '%s'\n", a.c_str());
            return 2;
        } else {
            positional.push_back(a);
        }
    }
    if (positional.size() < 2) {
        std::fprintf(stderr, "freerar: usage: freerar c [options] <archive> <input>...\n");
        return 2;
    }
    if (want_prompt_pw) {
        if (!stdin_is_tty()) {
            std::fprintf(stderr, "freerar: -p needs a terminal; use --password or --password-file in scripts\n");
            return 2;
        }
        opts.password = read_password_interactive("Password: ");
        if (opts.password.empty()) {
            std::fprintf(stderr, "freerar: empty password\n");
            return 2;
        }
    } else if (!password_file.empty()) {
        std::string perr;
        if (!read_password_file(password_file, opts.password, perr)) {
            std::fprintf(stderr, "freerar: %s\n", perr.c_str());
            return 2;
        }
    }
    std::string archive_path = positional[0];
    std::vector<std::string> inputs(positional.begin() + 1, positional.end());

    if (!format_set) {
        freerar::Format inferred;
        if (freerar::format_from_extension(archive_path, inferred)) {
            opts.format = inferred;
        } else {
            std::fprintf(stderr, "freerar: warning: unknown archive extension, using 7z (pass -f to choose)\n");
        }
    }
    if (!opts.password.empty() && opts.format != freerar::Format::Zip && opts.format != freerar::Format::Jar) {
        std::fprintf(stderr, "freerar: encryption is only supported for ZIP and JAR archives (AES-256 or ZipCrypto)\n");
        return exit_code(freerar::ErrorCode::Unsupported);
    }
    if (opts.use_zipcrypto && opts.password.empty()) {
        std::fprintf(stderr, "freerar: warning: --zipcrypto has no effect without a password\n");
    }

    ProgressPrinter pp;
    pp.tty = stderr_is_tty();
    pp.quiet = g_quiet;
    pp.verbose = g_verbose;
    auto fn = [&](const freerar::Progress& p) {
        pp.on_progress(p);
        return !g_interrupted.load();
    };
    freerar::Result r = freerar::create(archive_path, inputs, opts, fn);
    pp.finish();
    if (!r.ok) {
        std::fprintf(stderr, "freerar: %s\n", r.error.c_str());
        return exit_code(r.code == freerar::ErrorCode::Ok ? freerar::ErrorCode::General : r.code);
    }
    std::string enc = opts.password.empty() ? "" : (opts.use_zipcrypto ? ", encrypted (ZipCrypto)" : ", encrypted (AES-256)");
    std::printf("Created %s  (%s%s, %d entries, %s)\n", archive_path.c_str(),
                freerar::format_description(opts.format), enc.c_str(), r.entries,
                freerar::human_size(r.bytes).c_str());
    return 0;
}

int cmd_extract(int argc, char** argv) {
    freerar::ExtractOptions opts;
    bool want_prompt_pw = false;
    std::string password_file;
    std::vector<std::string> positional;
    for (int i = 0; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--") {
            for (int j = i + 1; j < argc; ++j) positional.push_back(argv[j]);
            break;
        }
        if (a == "-C" || a == "--directory" || a == "--output") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "freerar: %s needs a directory\n", a.c_str());
                return 2;
            }
            opts.destination = argv[++i];
        } else if (a == "-o" || a == "--overwrite") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "freerar: %s needs a mode (ask, overwrite, skip, rename)\n", a.c_str());
                return 2;
            }
            if (i + 1 >= argc) return 2;
            std::string m = argv[++i];
            if (m == "ask") opts.overwrite = freerar::OverwritePolicy::Ask;
            else if (m == "overwrite" || m == "yes") opts.overwrite = freerar::OverwritePolicy::Overwrite;
            else if (m == "skip" || m == "no") opts.overwrite = freerar::OverwritePolicy::Skip;
            else if (m == "rename") opts.overwrite = freerar::OverwritePolicy::Rename;
            else {
                std::fprintf(stderr, "freerar: unknown overwrite mode '%s' (ask, overwrite, skip, rename)\n", m.c_str());
                return 2;
            }
        } else if (a == "--no-symlinks") {
            opts.no_symlinks = true;
        } else if (a == "--no-permissions") {
            opts.preserve_permissions = false;
        } else if (a == "--no-times") {
            opts.preserve_mtime = false;
        } else if (a == "-p") {
            want_prompt_pw = true;
        } else if (a == "--password") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "freerar: --password needs a value\n");
                return 2;
            }
            opts.password = argv[++i];
        } else if (a == "--password-file") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "freerar: --password-file needs a file\n");
                return 2;
            }
            password_file = argv[++i];
        } else if (a == "--max-entries") {
            if (i + 1 >= argc) return 2;
            uint64_t v = 0;
            if (!parse_size(argv[++i], v)) {
                std::fprintf(stderr, "freerar: invalid --max-entries value\n");
                return 2;
            }
            opts.max_entries = v;
        } else if (a == "--max-total-size") {
            if (i + 1 >= argc) return 2;
            uint64_t v = 0;
            if (!parse_size(argv[++i], v)) {
                std::fprintf(stderr, "freerar: invalid --max-total-size value (try 500M, 2G)\n");
                return 2;
            }
            opts.max_total_bytes = v;
        } else if (a == "--max-file-size") {
            if (i + 1 >= argc) return 2;
            uint64_t v = 0;
            if (!parse_size(argv[++i], v)) {
                std::fprintf(stderr, "freerar: invalid --max-file-size value (try 100M)\n");
                return 2;
            }
            opts.max_file_bytes = v;
        } else if (a == "-h" || a == "--help") {
            print_usage(stdout);
            return 0;
        } else if (a.size() > 1 && a[0] == '-') {
            std::fprintf(stderr, "freerar: unknown extract option '%s'\n", a.c_str());
            return 2;
        } else {
            positional.push_back(a);
        }
    }
    if (positional.empty()) {
        std::fprintf(stderr, "freerar: usage: freerar x [options] <archive> [pattern...]\n");
        return 2;
    }
    if (want_prompt_pw) {
        if (!stdin_is_tty()) {
            std::fprintf(stderr, "freerar: -p needs a terminal; use --password or --password-file in scripts\n");
            return 2;
        }
        opts.password = read_password_interactive("Password: ");
    } else if (!password_file.empty()) {
        std::string perr;
        if (!read_password_file(password_file, opts.password, perr)) {
            std::fprintf(stderr, "freerar: %s\n", perr.c_str());
            return 2;
        }
    }
    std::string archive_path = positional[0];
    for (size_t i = 1; i < positional.size(); ++i) opts.include_patterns.push_back(positional[i]);

    bool interactive = opts.overwrite == freerar::OverwritePolicy::Ask && stdin_is_tty();
    freerar::OverwritePolicy always = freerar::OverwritePolicy::Ask;
    auto ask = [&](const std::string& path, uint64_t size) -> freerar::OverwritePolicy {
        if (always != freerar::OverwritePolicy::Ask) return always;
        if (!interactive) return freerar::OverwritePolicy::Skip;
        std::fprintf(stderr, "\nReplace %s (%s)?\n  [y]es, [n]o, [a]ll, [r]ename: ", path.c_str(),
                     freerar::human_size(size).c_str());
        std::fflush(stderr);
        char line[64];
        if (!std::fgets(line, sizeof line, stdin)) return freerar::OverwritePolicy::Skip;
        char c = static_cast<char>(std::tolower(static_cast<unsigned char>(line[0])));
        if (c == 'y') return freerar::OverwritePolicy::Overwrite;
        if (c == 'a') {
            always = freerar::OverwritePolicy::Overwrite;
            return always;
        }
        if (c == 'r') return freerar::OverwritePolicy::Rename;
        return freerar::OverwritePolicy::Skip;
    };

    ProgressPrinter pp;
    pp.tty = stderr_is_tty();
    pp.quiet = g_quiet;
    pp.verbose = g_verbose;
    auto fn = [&](const freerar::Progress& p) {
        pp.on_progress(p);
        return !g_interrupted.load();
    };
    freerar::Result r = freerar::extract(archive_path, opts, fn, ask);
    pp.finish();
    if (!r.ok) {
        std::fprintf(stderr, "freerar: %s\n", r.error.c_str());
        return exit_code(r.code == freerar::ErrorCode::Ok ? freerar::ErrorCode::General : r.code);
    }
    std::string where = opts.destination.empty() ? "." : opts.destination;
    std::printf("Extracted %d entries (%s) to %s", r.entries, freerar::human_size(r.bytes).c_str(), where.c_str());
    if (r.skipped > 0) std::printf(", %d skipped", r.skipped);
    std::printf("\n");
    return 0;
}

int cmd_list(int argc, char** argv) {
    bool short_mode = false;
    bool json = false;
    std::vector<std::string> positional;
    for (int i = 0; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-s" || a == "--short") short_mode = true;
        else if (a == "--json") json = true;
        else if (a == "-h" || a == "--help") {
            print_usage(stdout);
            return 0;
        } else if (a.size() > 1 && a[0] == '-') {
            std::fprintf(stderr, "freerar: unknown list option '%s'\n", a.c_str());
            return 2;
        } else {
            positional.push_back(a);
        }
    }
    if (positional.empty()) {
        std::fprintf(stderr, "freerar: usage: freerar l [options] <archive>\n");
        return 2;
    }
    freerar::ListResult r = freerar::list(positional[0]);
    if (!r.ok) {
        std::fprintf(stderr, "freerar: %s\n", r.error.c_str());
        return exit_code(r.code == freerar::ErrorCode::Ok ? freerar::ErrorCode::General : r.code);
    }
    if (json) {
        std::printf("{\"archive\":%s,\"entries\":[", json_escape(positional[0]).c_str());
        for (size_t i = 0; i < r.entries.size(); ++i) {
            const auto& e = r.entries[i];
            std::printf("%s{\"path\":%s,\"size\":%lld,\"mtime\":%lld,\"mode\":%s,\"is_dir\":%s,"
                        "\"is_symlink\":%s,\"is_encrypted\":%s,\"symlink\":%s}",
                        i ? "," : "", json_escape(e.path).c_str(), static_cast<long long>(e.size),
                        static_cast<long long>(e.mtime), json_escape(freerar::mode_string(e.mode)).c_str(),
                        e.is_dir ? "true" : "false", e.is_symlink ? "true" : "false",
                        e.is_encrypted ? "true" : "false", json_escape(e.symlink).c_str());
        }
        std::printf("],\"total_size\":%llu,\"entry_count\":%d}\n",
                    static_cast<unsigned long long>(r.total_size), static_cast<int>(r.entries.size()));
        return 0;
    }
    if (short_mode) {
        for (const auto& e : r.entries) std::printf("%s\n", e.path.c_str());
        return 0;
    }
    std::printf("%10s  %-16s  %-10s  %s\n", "Size", "Modified", "Mode", "Name");
    std::printf("%10s  %-16s  %-10s  %s\n", "----------", "----------------", "----------", "----");
    for (const auto& e : r.entries) {
        std::string size = e.is_dir ? "" : freerar::human_size(static_cast<uint64_t>(e.size));
        std::string name = e.path;
        if (e.is_dir && (name.empty() || name.back() != '/')) name += '/';
        if (e.is_encrypted) name += "  [encrypted]";
        std::printf("%10s  %-16s  %-10s  %s\n", size.c_str(), freerar::format_time(e.mtime).c_str(),
                    freerar::mode_string(e.mode).c_str(), name.c_str());
    }
    std::printf("\n%d entries, %s uncompressed\n", static_cast<int>(r.entries.size()),
                freerar::human_size(r.total_size).c_str());
    return 0;
}

int cmd_test(int argc, char** argv) {
    std::vector<std::string> positional;
    std::string password;
    std::string password_file;
    bool want_prompt_pw = false;
    for (int i = 0; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-h" || a == "--help") {
            print_usage(stdout);
            return 0;
        } else if (a == "-p") {
            want_prompt_pw = true;
        } else if (a == "--password") {
            if (i + 1 >= argc) return 2;
            password = argv[++i];
        } else if (a == "--password-file") {
            if (i + 1 >= argc) return 2;
            password_file = argv[++i];
        } else if (a.size() > 1 && a[0] == '-') {
            std::fprintf(stderr, "freerar: unknown test option '%s'\n", a.c_str());
            return 2;
        } else {
            positional.push_back(a);
        }
    }
    if (positional.empty()) {
        std::fprintf(stderr, "freerar: usage: freerar t [options] <archive>\n");
        return 2;
    }
    if (want_prompt_pw) {
        if (!stdin_is_tty()) {
            std::fprintf(stderr, "freerar: -p needs a terminal; use --password or --password-file in scripts\n");
            return 2;
        }
        password = read_password_interactive("Password: ");
    } else if (!password_file.empty()) {
        std::string perr;
        if (!read_password_file(password_file, password, perr)) {
            std::fprintf(stderr, "freerar: %s\n", perr.c_str());
            return 2;
        }
    }
    ProgressPrinter pp;
    pp.tty = stderr_is_tty();
    pp.quiet = g_quiet;
    pp.verbose = g_verbose;
    auto fn = [&](const freerar::Progress& p) {
        pp.on_progress(p);
        return !g_interrupted.load();
    };
    freerar::Result r = freerar::test(positional[0], fn, password);
    pp.finish();
    if (!r.ok) {
        std::fprintf(stderr, "freerar: %s: FAILED — %s\n", positional[0].c_str(), r.error.c_str());
        return exit_code(r.code == freerar::ErrorCode::Ok ? freerar::ErrorCode::General : r.code);
    }
    std::printf("OK — %s passed: %d entries, %s checked\n", positional[0].c_str(), r.entries,
                freerar::human_size(r.bytes).c_str());
    return 0;
}

int cmd_info(int argc, char** argv) {
    bool json = false;
    std::vector<std::string> positional;
    for (int i = 0; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--json") json = true;
        else if (a == "-h" || a == "--help") {
            print_usage(stdout);
            return 0;
        } else if (a.size() > 1 && a[0] == '-') {
            std::fprintf(stderr, "freerar: unknown info option '%s'\n", a.c_str());
            return 2;
        } else {
            positional.push_back(a);
        }
    }
    if (positional.empty()) {
        std::fprintf(stderr, "freerar: usage: freerar i <archive>\n");
        return 2;
    }
    freerar::ListResult r = freerar::list(positional[0]);
    if (!r.ok) {
        std::fprintf(stderr, "freerar: %s\n", r.error.c_str());
        return exit_code(r.code == freerar::ErrorCode::Ok ? freerar::ErrorCode::General : r.code);
    }
    int files = 0, dirs = 0, links = 0, enc = 0;
    for (const auto& e : r.entries) {
        if (e.is_dir) ++dirs;
        else if (e.is_symlink) ++links;
        else ++files;
        if (e.is_encrypted) ++enc;
    }
    uint64_t file_size = 0;
    {
        std::ifstream f(positional[0], std::ios::binary | std::ios::ate);
        if (f) {
            auto pos = f.tellg();
            if (pos > 0) file_size = static_cast<uint64_t>(pos);
        }
    }
    freerar::Format fmt;
    bool known = freerar::format_from_extension(positional[0], fmt);
    if (json) {
        std::printf("{\"archive\":%s,\"format\":%s,\"entries\":%d,\"files\":%d,\"folders\":%d,"
                    "\"symlinks\":%d,\"encrypted_entries\":%d,\"uncompressed_size\":%llu,"
                    "\"archive_size\":%llu}\n",
                    json_escape(positional[0]).c_str(),
                    known ? json_escape(freerar::format_name(fmt)).c_str() : "null",
                    static_cast<int>(r.entries.size()), files, dirs, links, enc,
                    static_cast<unsigned long long>(r.total_size),
                    static_cast<unsigned long long>(file_size));
        return 0;
    }
    std::printf("Archive:      %s\n", positional[0].c_str());
    std::printf("Format:       %s\n", known ? freerar::format_description(fmt) : "auto-detected by libarchive");
    std::printf("Entries:      %d (%d files, %d folders, %d symlinks)\n", static_cast<int>(r.entries.size()),
                files, dirs, links);
    if (enc > 0) {
        std::printf("Encrypted:    %d entries (ZIP/JAR: AES or ZipCrypto supported; other formats: extract with 7z/unrar)\n", enc);
    }
    std::printf("Uncompressed: %s\n", freerar::human_size(r.total_size).c_str());
    std::printf("Archive size: %s\n", freerar::human_size(file_size).c_str());
    if (r.total_size > 0 && file_size > 0) {
        double ratio = 100.0 * static_cast<double>(r.total_size) / static_cast<double>(file_size);
        std::printf("Ratio:        %.1f%%\n", ratio);
    }
    return 0;
}

int cmd_formats(int argc, char** argv) {
    bool json = false;
    for (int i = 0; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--json") json = true;
        else if (a == "-h" || a == "--help") {
            print_usage(stdout);
            return 0;
        } else {
            std::fprintf(stderr, "freerar: unknown formats option '%s'\n", a.c_str());
            return 2;
        }
    }
    std::vector<freerar::FormatInfo> caps = freerar::format_capabilities();
    if (json) {
        std::printf("{\"formats\":[");
        for (size_t i = 0; i < caps.size(); ++i) {
            const auto& c = caps[i];
            std::printf("%s{\"id\":%s,\"extensions\":%s,\"description\":%s,\"create\":%s,"
                        "\"encrypt\":%s,\"single_file\":%s}",
                        i ? "," : "", json_escape(c.id).c_str(), json_escape(c.extensions).c_str(),
                        json_escape(c.description).c_str(), c.can_create ? "true" : "false",
                        c.can_encrypt ? "true" : "false", c.single_file ? "true" : "false");
        }
        std::printf("],\"read_only\":[\"rar\",\"rar5\",\"cab\",\"lha\",\"lzh\",\"iso\",\"cpio\",\"ar/deb\","
                    "\"rpm\",\"lzma\",\"lzip\",\"compress\",\"docx\",\"xlsx\",\"pptx\",\"odt\",\"ods\","
                    "\"odp\",\"epub\",\"apk\",\"war\",\"warc\",\"mtree\"]}\n");
        return 0;
    }
    std::printf("%-8s %-12s %-6s %-8s %-6s %s\n", "ID", "Extension", "Create", "Encrypt", "Single", "Description");
    std::printf("%-8s %-12s %-6s %-8s %-6s %s\n", "--------", "------------", "------", "--------", "------",
                "--------------------------------");
    for (const auto& c : caps) {
        std::printf("%-8s %-12s %-6s %-8s %-6s %s\n", c.id, c.extensions, c.can_create ? "yes" : "no",
                    c.can_encrypt ? "yes" : "no", c.single_file ? "yes" : "no", c.description);
    }
    std::printf("\nEncryption: AES-256 (AE-2) and ZipCrypto are supported for ZIP and JAR archives.\n");
    std::printf("Reading additionally supports: rar, rar5, cab, lha/lzh, iso, cpio, ar/deb, rpm,\n"
                "lzma, lzip, compress (.Z), docx/xlsx/pptx/odt/ods/odp/epub/apk/war (ZIP-based),\n"
                "warc, mtree and any other format the linked libarchive reads.\n");
    return 0;
}

int cmd_convert(int argc, char** argv) {
    freerar::CreateOptions copts;
    freerar::ExtractOptions eopts;
    bool format_set = false;
    bool want_prompt_pw = false;
    bool want_prompt_new = false;
    std::string pw_file, new_pw_file;
    std::vector<std::string> positional;
    for (int i = 0; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-f" || a == "--format") {
            if (i + 1 >= argc) return 2;
            if (!freerar::parse_format(argv[++i], copts.format)) {
                std::fprintf(stderr, "freerar: unknown format '%s' (see 'freerar formats')\n", argv[i]);
                return 2;
            }
            format_set = true;
        } else if (a.size() == 2 && a[0] == '-' && a[1] >= '0' && a[1] <= '9') {
            copts.level = a[1] - '0';
        } else if (a == "-p") {
            want_prompt_pw = true;
        } else if (a == "--password") {
            if (i + 1 >= argc) return 2;
            eopts.password = argv[++i];
        } else if (a == "--password-file") {
            if (i + 1 >= argc) return 2;
            pw_file = argv[++i];
        } else if (a == "--new-password") {
            if (i + 1 >= argc) return 2;
            copts.password = argv[++i];
        } else if (a == "--new-password-file") {
            if (i + 1 >= argc) return 2;
            new_pw_file = argv[++i];
        } else if (a == "--zipcrypto") {
            copts.use_zipcrypto = true;
        } else if (a == "--exclude") {
            if (i + 1 >= argc) return 2;
            copts.excludes.push_back(argv[++i]);
        } else if (a == "-h" || a == "--help") {
            print_usage(stdout);
            return 0;
        } else if (a.size() > 1 && a[0] == '-') {
            std::fprintf(stderr, "freerar: unknown convert option '%s'\n", a.c_str());
            return 2;
        } else {
            positional.push_back(a);
        }
    }
    if (positional.size() != 2) {
        std::fprintf(stderr, "freerar: usage: freerar convert [options] <source> <destination>\n");
        return 2;
    }
    if (!format_set) {
        freerar::Format inferred;
        if (freerar::format_from_extension(positional[1], inferred)) {
            copts.format = inferred;
        } else {
            std::fprintf(stderr, "freerar: warning: unknown destination extension, using 7z (pass -f to choose)\n");
        }
    }
    if (want_prompt_pw) {
        if (!stdin_is_tty()) return 2;
        eopts.password = read_password_interactive("Source password: ");
    } else if (!pw_file.empty()) {
        std::string perr;
        if (!read_password_file(pw_file, eopts.password, perr)) {
            std::fprintf(stderr, "freerar: %s\n", perr.c_str());
            return 2;
        }
    }
    if (want_prompt_new) {
        copts.password = read_password_interactive("New password: ");
    } else if (!new_pw_file.empty()) {
        std::string perr;
        if (!read_password_file(new_pw_file, copts.password, perr)) {
            std::fprintf(stderr, "freerar: %s\n", perr.c_str());
            return 2;
        }
    }
    if (!copts.password.empty() && copts.format != freerar::Format::Zip && copts.format != freerar::Format::Jar) {
        std::fprintf(stderr, "freerar: output encryption is only supported for ZIP and JAR archives\n");
        return exit_code(freerar::ErrorCode::Unsupported);
    }
    ProgressPrinter pp;
    pp.tty = stderr_is_tty();
    pp.quiet = g_quiet;
    pp.verbose = g_verbose;
    auto fn = [&](const freerar::Progress& p) {
        pp.on_progress(p);
        return !g_interrupted.load();
    };
    freerar::Result r = freerar::convert(positional[0], positional[1], copts, eopts, fn);
    pp.finish();
    if (!r.ok) {
        std::fprintf(stderr, "freerar: %s\n", r.error.c_str());
        return exit_code(r.code == freerar::ErrorCode::Ok ? freerar::ErrorCode::General : r.code);
    }
    std::printf("Converted %s -> %s  (%s, %d entries, %s)\n", positional[0].c_str(), positional[1].c_str(),
                freerar::format_description(copts.format), r.entries, freerar::human_size(r.bytes).c_str());
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    // libarchive converts non-ASCII member names through the active locale.
    std::setlocale(LC_ALL, "");
    std::signal(SIGINT, on_sigint);
#if defined(SIGTERM)
    std::signal(SIGTERM, on_sigint);
#endif
    if (argc < 2) {
        print_usage(stderr);
        return 2;
    }
    std::string cmd = argv[1];
    if (cmd == "-h" || cmd == "--help" || cmd == "help") {
        print_usage(stdout);
        return 0;
    }
    if (cmd == "-V" || cmd == "--version" || cmd == "version") {
        print_version();
        return 0;
    }
    std::vector<char*> rest;
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-q" || a == "--quiet") {
            g_quiet = true;
            continue;
        }
        if (a == "-v" || a == "--verbose") {
            g_verbose = true;
            continue;
        }
        rest.push_back(argv[i]);
    }
    int n = static_cast<int>(rest.size());
    char** av = rest.empty() ? nullptr : rest.data();

    if (cmd == "c" || cmd == "create" || cmd == "a" || cmd == "add") return cmd_create(n, av);
    if (cmd == "x" || cmd == "extract" || cmd == "e") return cmd_extract(n, av);
    if (cmd == "l" || cmd == "list") return cmd_list(n, av);
    if (cmd == "t" || cmd == "test") return cmd_test(n, av);
    if (cmd == "i" || cmd == "info") return cmd_info(n, av);
    if (cmd == "convert") return cmd_convert(n, av);
    if (cmd == "formats") return cmd_formats(n, av);

    std::fprintf(stderr, "freerar: unknown command '%s'\n\n", cmd.c_str());
    print_usage(stderr);
    return 2;
}
