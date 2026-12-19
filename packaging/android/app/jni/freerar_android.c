// FreeRAR Android — native extraction core (libarchive) + JNI bridge.
// JNIEnv=native returns NULL on success, "PASSWORD_REQUIRED",
// "WRONG_PASSWORD", or a human-readable error message.
// Build with -DFREERAR_HOST_TEST to get a small host CLI for tests.
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef FREERAR_HOST_TEST
#include <jni.h>
#endif
#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define FR_PATH_MAX 4096

static int mkdir_p(const char *path, mode_t mode) {
    char tmp[FR_PATH_MAX];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) return -1;
    memcpy(tmp, path, len + 1);
    while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, mode) != 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(tmp, mode) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int mkdir_parents(const char *file_path) {
    char tmp[FR_PATH_MAX];
    size_t len = strlen(file_path);
    if (len == 0 || len >= sizeof(tmp)) return -1;
    memcpy(tmp, file_path, len + 1);
    char *slash = strrchr(tmp, '/');
    if (!slash) return 0;
    *slash = '\0';
    if (tmp[0] == '\0') return 0;
    return mkdir_p(tmp, 0755);
}

// Reject absolute paths and any ".." component; empty inner components too.
static int safe_rel_path(const char *name) {
    if (!name || !*name || name[0] == '/') return 0;
    const char *s = name;
    while (*s) {
        const char *slash = strchr(s, '/');
        size_t len = slash ? (size_t)(slash - s) : strlen(s);
        if (len == 0) {
            if (slash && slash[1] != '\0') return 0;
        } else if (len == 2 && s[0] == '.' && s[1] == '.') {
            return 0;
        }
        if (!slash) break;
        s = slash + 1;
    }
    return 1;
}

static int looks_like_password_error(const char *msg) {
    if (!msg) return 0;
    char low[256];
    size_t i = 0;
    for (; msg[i] && i + 1 < sizeof(low); i++) {
        char c = msg[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        low[i] = c;
    }
    low[i] = '\0';
    return strstr(low, "passphrase") != NULL || strstr(low, "password") != NULL ||
           strstr(low, "encrypt") != NULL || strstr(low, "decrypt") != NULL;
}

static int has_single_file_ext(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot || dot[1] == '\0') return 0;
    char ext[16];
    size_t n = 0;
    for (dot++; *dot && n + 1 < sizeof(ext); dot++) {
        char c = *dot;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        ext[n++] = c;
    }
    ext[n] = '\0';
    return strcmp(ext, "gz") == 0 || strcmp(ext, "tgz") == 0 ||
           strcmp(ext, "bz2") == 0 || strcmp(ext, "tbz2") == 0 ||
           strcmp(ext, "xz") == 0 || strcmp(ext, "txz") == 0 ||
           strcmp(ext, "zst") == 0 || strcmp(ext, "tzst") == 0 ||
           strcmp(ext, "lz4") == 0 || strcmp(ext, "lzma") == 0 ||
           strcmp(ext, "lzip") == 0 || strcmp(ext, "lzo") == 0 ||
           strcmp(ext, "z") == 0;
}

static void strip_extension(const char *name, char *out, size_t out_sz) {
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    snprintf(out, out_sz, "%s", base);
    char *dot = strrchr(out, '.');
    if (dot && dot != out) *dot = '\0';
    if (out[0] == '\0') snprintf(out, out_sz, "extracted");
}

// Extract archive_path into dest_dir.
// Returns 0 = ok, 1 = password required, 2 = wrong password, 3 = error
// (errbuf holds the message for return 3).
int freerar_extract_core(const char *archive_path, const char *dest_dir,
                         const char *password, char *errbuf, size_t errsz) {
    if (errbuf && errsz > 0) errbuf[0] = '\0';
    const int have_password = password != NULL && password[0] != '\0';
    if (!archive_path || !dest_dir) {
        if (errbuf) snprintf(errbuf, errsz, "invalid arguments");
        return 3;
    }
    if (mkdir_p(dest_dir, 0755) != 0) {
        if (errbuf) snprintf(errbuf, errsz, "cannot create output directory");
        return 3;
    }

    struct archive *a = archive_read_new();
    if (!a) {
        if (errbuf) snprintf(errbuf, errsz, "out of memory");
        return 3;
    }
    // Raw single-file compressed streams are only enabled for compressed-file
    // extensions so arbitrary/unknown files are rejected instead of being
    // copied out as "data".
    const int allow_raw = has_single_file_ext(archive_path);
    archive_read_support_filter_all(a);
    archive_read_support_format_all(a);
    if (allow_raw) archive_read_support_format_raw(a);
    if (have_password) archive_read_add_passphrase(a, password);

    if (archive_read_open_filename(a, archive_path, 65536) != ARCHIVE_OK) {
        const char *m = archive_error_string(a);
        int rc;
        if (looks_like_password_error(m)) {
            rc = have_password ? 2 : 1;
        } else {
            if (errbuf) snprintf(errbuf, errsz, "%s", m ? m : "cannot open archive");
            rc = 3;
        }
        archive_read_free(a);
        return rc;
    }

    // Raw single-file streams (.gz/.xz/.bz2/.zst/.lz4) get a name derived from
    // the archive file name (e.g. photo.jpg.gz -> photo.jpg). The format is
    // only known after the first header is read.
    char raw_name[256];
    raw_name[0] = '\0';
    if (allow_raw) strip_extension(archive_path, raw_name, sizeof(raw_name));
    int format_checked = 0;
    int is_raw = 0;

    int files_written = 0;
    int rc = 0;
    int password_state = 0; // 1 = required, 2 = wrong

    for (;;) {
        struct archive_entry *entry = NULL;
        int r = archive_read_next_header(a, &entry);
        if (r == ARCHIVE_EOF) break;
        if (r < ARCHIVE_WARN) {
            const char *m = archive_error_string(a);
            if (looks_like_password_error(m)) {
                password_state = have_password ? 2 : 1;
            } else {
                if (errbuf) snprintf(errbuf, errsz, "%s", m ? m : "corrupt or unsupported archive");
                rc = 3;
            }
            break;
        }
        if (!format_checked) {
            format_checked = 1;
            is_raw = allow_raw && archive_format(a) == ARCHIVE_FORMAT_RAW;
        }
        if (archive_entry_is_encrypted(entry) && !have_password) {
            password_state = 1;
            break;
        }
        const char *entry_name = archive_entry_pathname_utf8(entry);
        if (!entry_name || !*entry_name) entry_name = archive_entry_pathname(entry);
        if (is_raw) entry_name = raw_name;
        if (!entry_name || !*entry_name || !safe_rel_path(entry_name)) continue;

        char rel[FR_PATH_MAX];
        snprintf(rel, sizeof(rel), "%s", entry_name);
        size_t rl = strlen(rel);
        while (rl > 1 && rel[rl - 1] == '/') rel[--rl] = '\0';
        if (rl == 0) continue;

        char target[FR_PATH_MAX];
        if ((size_t)snprintf(target, sizeof(target), "%s/%s", dest_dir, rel) >= sizeof(target)) {
            continue;
        }

        mode_t ftype = archive_entry_filetype(entry);
        if (ftype == AE_IFDIR) {
            mkdir_p(target, 0755);
            continue;
        }
        if (ftype != AE_IFREG && ftype != 0) continue; // skip symlinks/special files
        if (mkdir_parents(target) != 0) {
            if (errbuf) snprintf(errbuf, errsz, "cannot create parent directory");
            rc = 3;
            break;
        }
        int fd = open(target, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) {
            if (errbuf) snprintf(errbuf, errsz, "cannot write extracted file");
            rc = 3;
            break;
        }

        int entry_failed = 0;
        int write_failed = 0;
        for (;;) {
            const void *buff = NULL;
            size_t size = 0;
            la_int64_t offset = 0;
            r = archive_read_data_block(a, &buff, &size, &offset);
            if (r == ARCHIVE_EOF) break;
            if (r < ARCHIVE_WARN) {
                entry_failed = r;
                break;
            }
            if (size == 0) continue;
            if (lseek(fd, (off_t)offset, SEEK_SET) < 0) {
                entry_failed = ARCHIVE_FATAL;
                write_failed = 1;
                break;
            }
            const unsigned char *p = (const unsigned char *)buff;
            size_t left = size;
            while (left > 0) {
                ssize_t w = write(fd, p, left);
                if (w <= 0) {
                    if (w < 0 && errno == EINTR) continue;
                    entry_failed = ARCHIVE_FATAL;
                    write_failed = 1;
                    break;
                }
                p += w;
                left -= (size_t)w;
            }
            if (entry_failed) break;
        }
        close(fd);
        if (entry_failed) {
            unlink(target);
            const char *m = archive_error_string(a);
            if (write_failed) {
                if (errbuf) snprintf(errbuf, errsz, "error writing extracted file");
                rc = 3;
            } else if (looks_like_password_error(m) || archive_entry_is_encrypted(entry)) {
                password_state = have_password ? 2 : 1;
            } else {
                if (errbuf) snprintf(errbuf, errsz, "%s", m ? m : "error reading archive data");
                rc = 3;
            }
            break;
        }
        files_written++;
    }

    if (rc == 0) {
        if (password_state == 1) rc = 1;
        else if (password_state == 2) rc = 2;
        else if (files_written == 0) {
            if (errbuf) snprintf(errbuf, errsz, "archive contains no extractable files");
            rc = 3;
        }
    }
    archive_read_free(a);
    return rc;
}

#ifndef FREERAR_HOST_TEST
JNIEXPORT jstring JNICALL
Java_org_freerar_android_MainActivity_nativeExtract(JNIEnv *env, jclass clazz,
        jstring j_archive, jstring j_dest, jstring j_password) {
    (void)clazz;
    const char *archive_path = (*env)->GetStringUTFChars(env, j_archive, NULL);
    const char *dest_dir = (*env)->GetStringUTFChars(env, j_dest, NULL);
    const char *password = j_password ? (*env)->GetStringUTFChars(env, j_password, NULL) : NULL;
    char errbuf[512];
    errbuf[0] = '\0';
    jstring result = NULL;
    int rc = freerar_extract_core(archive_path, dest_dir, password, errbuf, sizeof(errbuf));
    if (rc == 0) result = NULL;
    else if (rc == 1) result = (*env)->NewStringUTF(env, "PASSWORD_REQUIRED");
    else if (rc == 2) result = (*env)->NewStringUTF(env, "WRONG_PASSWORD");
    else result = (*env)->NewStringUTF(env, errbuf[0] ? errbuf : "extraction failed");
    if (password) (*env)->ReleaseStringUTFChars(env, j_password, password);
    if (dest_dir) (*env)->ReleaseStringUTFChars(env, j_dest, dest_dir);
    if (archive_path) (*env)->ReleaseStringUTFChars(env, j_archive, archive_path);
    return result;
}
#else
int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <archive> <dest-dir> [password]\n", argv[0]);
        return 2;
    }
    char err[512];
    err[0] = '\0';
    int rc = freerar_extract_core(argv[1], argv[2], argc > 3 ? argv[3] : NULL, err, sizeof(err));
    if (rc == 0) { printf("OK\n"); return 0; }
    if (rc == 1) { printf("PASSWORD_REQUIRED\n"); return 1; }
    if (rc == 2) { printf("WRONG_PASSWORD\n"); return 2; }
    printf("ERROR: %s\n", err);
    return 3;
}
#endif
