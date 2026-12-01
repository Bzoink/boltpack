/*
 * main.c -- macOS / Mac OS X CLI frontend for BoltPack
 *
 * Target:   macOS 11+ (the supplied build target is arm64-apple-macosx11)
 * Compiler: Apple Clang (Xcode) or arm64-apple-macosx-gcc cross-compiler
 *
 * POSIX I/O and directory recursion share the Linux frontend design.
 * This frontend additionally:
 *
 *   On CREATE:
 *   - Adds a BP_TYPE_META entry (platform=BP_OS_MACOSX, Unix-family 2-byte
 *     mode) immediately after each BP_TYPE_DATA or BP_TYPE_DIR entry.
 *   - If the file has a non-empty resource fork, adds a BP_TYPE_RSRC entry
 *     immediately after the BP_TYPE_DATA entry (before the META entry).
 *   - If the file has Finder info (Type, Creator, flags), adds a second
 *     BP_TYPE_META entry (platform=BP_OS_MACOS9, Classic Mac format) after
 *     the Unix-mode META entry.
 *
 *   On EXTRACT:
 *   - BP_TYPE_RSRC: restores resource fork via setxattr(XATTR_RESOURCEFORK).
 *   - BP_TYPE_META platform=BP_OS_MACOSX: restores Unix mode via chmod().
 *   - BP_TYPE_META platform=BP_OS_MACOS9: restores Finder info via
 *     setxattr("com.apple.FinderInfo").
 *
 * Metadata formats (from format.md):
 *
 *   Unix-family mode meta (platform = BP_OS_MACOSX = 0x03):
 *     Offset  Size  Field
 *     0       2     mode  Unix permissions (low 9 bits of mode_t)
 *
 *   Classic Mac meta (platform = BP_OS_MACOS9 = 0x02), shared with the
 *   Mac OS 9 frontend:
 *     Offset  Size  Field
 *     0       4     type         Finder Type code
 *     4       4     creator      Finder Creator code
 *     8       2     finder_flags Finder flags (big-endian, as in FinderInfo)
 *     Total: 10 bytes
 *   Older versions of this tool wrote 18 bytes (flags little-endian, then a
 *   creation and a modification date); those records are still read.
 *
 * For Intel Mac builds: -DBP_CREATOR_CPU=BP_CPU_X86_64
 *
 * Cross-compilation from Linux:
 *   arm64-apple-macosx11-clang -ansi -pedantic -Wall -Wextra -O2 \
 *       -I src/core                           \
 *       src/core/compress.c src/core/archiver.c                  \
 *       src/core/bp_codepage.c                                   \
 *       src/frontend/macosx/main.c                               \
 *       src/core/boltlz.c                               \
 *       -o boltpack
 *
 * ANSI C (C89/C90) throughout (with POSIX + Apple extensions).
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L

#define BP_CREATOR_OS  BP_OS_MACOSX
#ifndef BP_CREATOR_CPU
#define BP_CREATOR_CPU BP_CPU_ARM64
#endif

#include "../../core/archiver.h"
#include "../common/micro_target_cli.h"
#include "../../core/bp_time.h"
#include "../../core/compress.h"
#include "../../core/fluff.h"
#include "../../core/bp_codepage.h"
#include "../../core/archive_name.h"
#include "../common/target_profiles.h"
#include "../common/native_attrs.h"
/* Mac OS X before 10.10 lacks the openat() family and, before 10.13,
 * futimens()/utimensat().  Emulate them with fchdir() on one path component so
 * extraction stays anchored to held directory descriptors; see legacy_at.h.
 * Define BP_FORCE_LEGACY_AT to use it on any host, BP_NO_LEGACY_AT to opt out. */
#if defined(BP_FORCE_LEGACY_AT) || \
    (defined(__APPLE__) && !defined(BP_NO_LEGACY_AT) && \
     defined(__ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__) && \
     __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ < 101000)
#define BP_MACOS_LEGACY_AT 1
#include "../posix/legacy_at.h"
#endif
#include "../posix/extract_paths.h"
#include "../posix/archive_preflight.h"
#include "../cpm86/cpm86_path.h"
#include "../atari/atari_path.h"
#include "../x68k/x68k_path_index.h"
#ifdef BOLTPACK_NET
#include "../common/bp_net_cli.h"
#endif

#include <sys/xattr.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/time.h>
#include <dirent.h>
#include <unistd.h>
#include <errno.h>
#include <stdarg.h>
#include <utime.h>
#include <fcntl.h>
#include <signal.h>
#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#endif

/* Encrypted archives (format 8): the secret options, the prompt, the cli_* wrappers.  Before the first add_entry_ex call. */
#include "../common/enc_cli.h"

/* 64-bit builds default to Fluff (256 KiB blocks); 32-bit keeps BoltLZ. */
#if defined(__LP64__) || defined(_LP64)
#define BP_DEFAULT_METHOD BP_METHOD_FLUFF
#define BP_TAG_BOLTLZ_DEFAULT ""
#define BP_TAG_FLUFF_DEFAULT " (default)"
#define BP_TAG_BLOCK_DEFAULT "256k with Fluff, otherwise 32k"
#else
#define BP_DEFAULT_METHOD BP_METHOD_BOLTLZ
#define BP_TAG_BOLTLZ_DEFAULT " (default)"
#define BP_TAG_FLUFF_DEFAULT ""
#define BP_TAG_BLOCK_DEFAULT "32k, 256k with -F"
#endif

/* Some C library headers hide this POSIX declaration under strict C89 mode. */
extern int mkstemp(char *template_path);

/* ---- macOS metadata sizes --------------------------------------------- */

/* Resource fork: limit per-file to 16 MB (in practice much smaller) */
#define MACOS_RSRC_MAX    (16 * 1024 * 1024)

/* Unix-family mode meta: 2 bytes */
#define MACOS_MODE_META_SIZE  2

/* Classic Mac meta (platform BP_OS_MACOS9): Type(4) + Creator(4) + Finder
 * flags(2, big-endian).  This is the record the Mac OS 9 frontend writes and
 * the only size it reads, so this tool writes the same 10 bytes. */
#define MACOS_CLASSIC_META_SIZE  10

/* Older versions of this tool wrote Type(4) + Creator(4) + flags(2, little
 * endian) + crdate(4) + mdate(4).  They are still read. */
#define MACOS_CLASSIC_META_SIZE_DATED  18

/* Buffer large enough for Classic Mac meta */
#define MACOS_META_BUF_SIZE      (MACOS_CLASSIC_META_SIZE_DATED + 4)

/* macOS Finder info xattr name and size */
#define APPLE_FINDERINFO_XATTR  "com.apple.FinderInfo"
#define APPLE_FINDERINFO_SIZE   32

/* Mac epoch: seconds between 1904-01-01 and 1970-01-01 */
#define MAC_EPOCH_DELTA  2082844800UL

/* ---- verbosity --------------------------------------------------------- */

#define VERB_DEFAULT 0
#define VERB_QUIET   1
#define VERB_SILENT  2

static int g_verbosity = VERB_DEFAULT;
static int g_volume_mode;              /* -v SIZE: write a volume set */
static bp_uint64 g_volume_size;        /* bytes per volume */
static const char *g_volume_size_text; /* as typed, for messages */
static int g_pause;                    /* --pause: ask for media */
static int g_target_classic_hfs;
static int g_target_amiga_68k;
static int g_target_dos_family;
static int g_target_cpm86;
static int g_target_atari;
static int g_target_ql;
static int g_target_riscos;
static int g_target_x68000;
static target_profile_t g_mac_auto_profile = TARGET_PROFILE_NONE;
static target_profile_t g_mac_report_profile = TARGET_PROFILE_NONE;
static target_profile_t g_mac_utf8_profile = TARGET_PROFILE_NONE;
static int g_mac_auto_write_jobs;

/* ---- native attribute container state --------------------------------- */

/* BOLTPACK_DEBUG=1 traces every extended attribute seen, stored, skipped or
 * restored.  The counters feed the end-of-run summaries. */
static int g_nattr_debug;
static unsigned long g_nattr_subjects_stored;   /* containers written */
static unsigned long g_nattr_items_stored;      /* attributes written */
static unsigned long g_nattr_items_skipped;     /* not stored (see messages) */
static unsigned long g_nattr_items_restored;    /* attributes applied */
static unsigned long g_nattr_items_failed;      /* could not be applied */
static unsigned long g_classic_date_partial;    /* partial only for dates */

/* Trace one line when BOLTPACK_DEBUG is set. */
static void nattr_trace(const char *fmt, ...)
{
    va_list ap;
    if (!g_nattr_debug) return;
    fputs("boltpack[debug]: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* Attributes that never travel in the container: the resource fork and Finder
 * info have their own entries, and the rest are managed by the system (an
 * ACL blob, kernel-set provenance records) and cannot be meaningfully copied.
 * Returns 0 for an ordinary attribute, 1 when another entry carries it, 2 for
 * a system-managed name. */
static int nattr_reserved_name(const char *name)
{
    if (strcmp(name, "com.apple.ResourceFork") == 0 ||
        strcmp(name, "com.apple.FinderInfo") == 0)
        return 1;
    if (strncmp(name, "com.apple.system.", 17) == 0 ||
        strcmp(name, "com.apple.rootless") == 0 ||
        strcmp(name, "com.apple.macl") == 0 ||
        strcmp(name, "com.apple.provenance") == 0)
        return 2;
    return 0;
}
static const char *g_target_dos_profile_label;

static const char *mac_legacy_target_label(void)
{
    if (g_target_classic_hfs) return "Classic HFS";
    if (g_target_amiga_68k) return "AmigaOS 68k";
    if (g_target_atari) return "Atari ST";
    if (g_target_ql) return "Sinclair QL";
    if (g_target_riscos) return "RISC OS";
    if (g_target_x68000) return "X68000";
    if (g_mac_utf8_profile != TARGET_PROFILE_NONE) return "UTF-8 target";
    if (g_target_dos_profile_label != NULL) return g_target_dos_profile_label;
    return "legacy target";
}

/* ---- bp_io_t adapters for FILE * --------------------------------------- */

static long file_read(void *handle, void *buf, bp_uint32 count)
{
    return (long)fread(buf, 1, (size_t)count, (FILE *)handle);
}

static long file_write(void *handle, const void *buf, bp_uint32 count)
{
    return (long)fwrite(buf, 1, (size_t)count, (FILE *)handle);
}

/* Core diagnostic callback: print archiver log messages to stderr. */
static void cli_log_stderr(const char *msg, void *user_data)
{
    (void)user_data;
    fprintf(stderr, "%s\n", msg);
}

static int file_seek(void *handle, bp_off_t offset, int origin)
{
    return fseeko((FILE *)handle, (off_t)offset, origin);
}

static bp_off_t file_tell(void *handle)
{
    return (bp_off_t)ftello((FILE *)handle);
}

static void bp_io_from_file(bp_io_t *io, FILE *fp)
{
    io->read   = file_read;
    io->write  = file_write;
    io->seek   = file_seek;
    io->tell   = file_tell;
    io->handle = fp;
}

#include "../common/volume_size.h"
#include "../common/volume_one.h"
#define BP_VOL_NO_NOTE 1
#include "../posix/volume_files.h"

/* Create an exclusive temporary archive beside target so rename stays on the
 * same filesystem.  mkstemp starts at mode 0600; callers restore the archive's
 * previous mode, or the normal create mode filtered by the process umask. */
/* The staging file of the running command: removed when the command is interrupted (SIGINT, SIGTERM), so Ctrl+C leaves no
 * ".bp_tmp.XXXXXX" file beside the archive.  Cleared when the stage is published. */
static char g_stage_path[4096 + 64] = "";

static void stage_signal_handler(int sig)
{
    if (g_stage_path[0] != '\0') unlink(g_stage_path);     /* unlink is async-signal-safe */
    signal(sig, SIG_DFL);
    raise(sig);
}

static void stage_done(void)
{
    g_stage_path[0] = '\0';
}

static int make_archive_stage(const char *target, char *stage, size_t cap)
{
    static const char suffix[] = ".bp_tmp.XXXXXX";
    size_t n = strlen(target);
    int fd;
    if (n + sizeof(suffix) > cap) { errno = ENAMETOOLONG; return -1; }
    memcpy(stage, target, n);
    memcpy(stage + n, suffix, sizeof(suffix));
    fd = mkstemp(stage);
    if (fd >= 0 && strlen(stage) < sizeof g_stage_path) {
        memcpy(g_stage_path, stage, strlen(stage) + 1);
        signal(SIGINT, stage_signal_handler);
        signal(SIGTERM, stage_signal_handler);
    }
    return fd;
}

static int archive_mode_for_stage(const char *target, mode_t *mode,
                                  struct stat *snapshot, int must_exist)
{
    if (lstat(target, snapshot) == 0) {
        if (!S_ISREG(snapshot->st_mode)) { errno = EINVAL; return -1; }
        if (must_exist && snapshot->st_nlink > 1) {          /* replacing it would break the other links; the Linux CLI refuses too */
            fprintf(stderr, "boltpack: refusing to replace an archive with multiple hard links: %s\n", target);
            errno = EMLINK;
            return -2;
        }
        *mode = snapshot->st_mode & 07777;
        return 0;
    }
    if (errno != ENOENT || must_exist) return -1;
    {
        mode_t mask = umask(0);
        (void)umask(mask);
        *mode = (mode_t)(0666 & ~mask);
    }
    memset(snapshot, 0, sizeof(*snapshot));
    return 0;
}

static int archive_target_unchanged(const char *target,
                                    const struct stat *snapshot)
{
    struct stat now;
    if (lstat(target, &now) != 0) return 0;
    return S_ISREG(now.st_mode) && now.st_dev == snapshot->st_dev &&
           now.st_ino == snapshot->st_ino && now.st_size == snapshot->st_size &&
           now.st_mtime == snapshot->st_mtime &&
           now.st_ctime == snapshot->st_ctime;
}

static int copy_archive_stream(FILE *src, FILE *dst)
{
    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), src)) != 0) {
        if (fwrite(buf, 1, n, dst) != n) return -1;
    }
    return ferror(src) ? -1 : 0;
}

/* ---- read-only memory buffer I/O (for metadata payloads) -------------- */

typedef struct {
    const unsigned char *buf;
    bp_uint32            size;
    bp_uint32            pos;
} rbuf_ctx_t;

static long rbuf_read_fn(void *handle, void *buf, bp_uint32 count)
{
    rbuf_ctx_t *ctx = (rbuf_ctx_t *)handle;
    if (ctx->pos >= ctx->size) return 0;
    if (count > ctx->size - ctx->pos) count = ctx->size - ctx->pos;
    memcpy(buf, ctx->buf + ctx->pos, (size_t)count);
    ctx->pos += count;
    return (long)count;
}

static long rbuf_write_fn(void *handle, const void *buf, bp_uint32 count)
{
    (void)handle; (void)buf; (void)count;
    return -1;
}

static int rbuf_seek_fn(void *handle, bp_off_t offset, int origin)
{
    rbuf_ctx_t *ctx = (rbuf_ctx_t *)handle;
    long newpos;
    if (origin == SEEK_SET)       newpos = (long)offset;
    else if (origin == SEEK_CUR)  newpos = (long)ctx->pos  + (long)offset;
    else if (origin == SEEK_END)  newpos = (long)ctx->size + (long)offset;
    else return -1;
    if (newpos < 0 || (bp_uint32)newpos > ctx->size) return -1;
    ctx->pos = (bp_uint32)newpos;
    return 0;
}

static bp_off_t rbuf_tell_fn(void *handle)
{
    return (bp_off_t)((rbuf_ctx_t *)handle)->pos;
}

static void bp_io_from_rbuf(bp_io_t *io, rbuf_ctx_t *ctx)
{
    io->read   = rbuf_read_fn;
    io->write  = rbuf_write_fn;
    io->seek   = rbuf_seek_fn;
    io->tell   = rbuf_tell_fn;
    io->handle = ctx;
}

/* ---- write-only memory buffer I/O (for receiving metadata on extract) - */

typedef struct {
    unsigned char *buf;
    bp_uint32      cap;
    bp_uint32      len;
    bp_uint32      pos;
} wbuf_ctx_t;

static long wbuf_read_fn(void *handle, void *buf, bp_uint32 count)
{
    (void)handle; (void)buf; (void)count;
    return -1;
}

static long wbuf_write_fn(void *handle, const void *data, bp_uint32 count)
{
    wbuf_ctx_t *ctx = (wbuf_ctx_t *)handle;
    if (ctx->pos + count > ctx->cap) count = ctx->cap - ctx->pos;
    if (count == 0) return 0;
    memcpy(ctx->buf + ctx->pos, data, (size_t)count);
    ctx->pos += count;
    if (ctx->pos > ctx->len) ctx->len = ctx->pos;
    return (long)count;
}

static int wbuf_seek_fn(void *handle, bp_off_t offset, int origin)
{
    wbuf_ctx_t *ctx = (wbuf_ctx_t *)handle;
    long newpos;
    if (origin == SEEK_SET)       newpos = (long)offset;
    else if (origin == SEEK_CUR)  newpos = (long)ctx->pos + (long)offset;
    else if (origin == SEEK_END)  newpos = (long)ctx->len + (long)offset;
    else return -1;
    if (newpos < 0 || (bp_uint32)newpos > ctx->cap) return -1;
    ctx->pos = (bp_uint32)newpos;
    return 0;
}

static bp_off_t wbuf_tell_fn(void *handle)
{
    return (bp_off_t)((wbuf_ctx_t *)handle)->pos;
}

/*
 * meta_extract_t: captures metadata payload bytes during extraction.
 * io MUST be first so that (meta_extract_t *)out_io is valid.
 */
#define META_EXTRACT_BUF  (MACOS_CLASSIC_META_SIZE_DATED + 4)

typedef struct {
    bp_io_t       io;                      /* MUST be first */
    wbuf_ctx_t    wctx;
    unsigned char buf[META_EXTRACT_BUF];
} meta_extract_t;

/*
 * rsrc_extract_t: captures resource fork bytes during extraction.
 * io MUST be first.
 * Resource forks are variable-length so we use a malloc'd buffer.
 */
typedef struct {
    bp_io_t        io;                     /* MUST be first */
    unsigned char *buf;
    bp_uint32      cap;
    bp_uint32      len;
    bp_uint32      pos;
} rsrc_extract_t;

static long rsrc_write_fn(void *handle, const void *data, bp_uint32 count)
{
    rsrc_extract_t *ctx = (rsrc_extract_t *)handle;
    unsigned char  *newbuf;
    bp_uint32       need;

    if (ctx->pos + count > ctx->cap) {
        need = ctx->pos + count;
        if (need < ctx->cap * 2) need = ctx->cap * 2;
        newbuf = (unsigned char *)realloc(ctx->buf, (size_t)need);
        if (!newbuf) return -1;
        ctx->buf = newbuf;
        ctx->cap = need;
    }
    memcpy(ctx->buf + ctx->pos, data, (size_t)count);
    ctx->pos += count;
    if (ctx->pos > ctx->len) ctx->len = ctx->pos;
    return (long)count;
}

static long rsrc_read_fn(void *handle, void *buf, bp_uint32 count)
{
    (void)handle; (void)buf; (void)count;
    return -1;
}

static int rsrc_seek_fn(void *handle, bp_off_t offset, int origin)
{
    rsrc_extract_t *ctx = (rsrc_extract_t *)handle;
    long newpos;
    if (origin == SEEK_SET)       newpos = (long)offset;
    else if (origin == SEEK_CUR)  newpos = (long)ctx->pos + (long)offset;
    else if (origin == SEEK_END)  newpos = (long)ctx->len + (long)offset;
    else return -1;
    if (newpos < 0) return -1;
    ctx->pos = (bp_uint32)newpos;
    return 0;
}

static bp_off_t rsrc_tell_fn(void *handle)
{
    return (bp_off_t)((rsrc_extract_t *)handle)->pos;
}

/* ---- error messages ---------------------------------------------------- */

static const char *bp_strerror(int code)
{
    switch (code) {
    case BP_OK:                    return "success";
    case BP_ERR_IO:                return "I/O error";
    case BP_ERR_NOMEM:             return "out of memory";
    case BP_ERR_MAGIC:             return "not a BoltPack archive (bad magic)";
#ifdef BOLTPACK_ENCRYPTION
    case BP_ERR_VERSION:           return "unsupported archive version (this build reads archive formats 7, 8 and Micro 1)";
    case BP_ERR_PASSWORD:          return "wrong or missing password or key";
    case BP_ERR_UNSUPPORTED_CIPHER:return "unsupported encryption settings (or a cost above this reader's limits)";
    case BP_ERR_NOT_ENCRYPTED:     return "the archive is not encrypted";
    case BP_ERR_ENTROPY:           return "no random source is available for encryption";
    case BP_ERR_KEY_BUDGET:        return "this archive has used up its key budget: extract it and create it again";
#else
    case BP_ERR_VERSION:           return "unsupported archive version";
#endif
    case BP_ERR_CHECKSUM:          return "checksum mismatch";
    case BP_ERR_CORRUPT:           return "archive is corrupt";
    case BP_ERR_TRUNCATED:         return "unexpected end of file";
    case BP_ERR_OVERFLOW:          return "size exceeds platform limits";
    case BP_ERR_NAME_TOO_LONG:     return "file name too long";
    case BP_ERR_UNSUPPORTED_FEATURE:return "unsupported archive feature";
    case BP_ERR_UNSUPPORTED_METHOD:return "unsupported compression method";
    case BP_ERR_COMPRESS:          return "compression failed";
    case BP_ERR_DECOMPRESS:        return "decompression failed";
    case BP_ERR_ABORTED:           return "operation aborted";
    case BP_ERR_NOT_FOUND:         return "entry not found";
    case BP_ERR_INVALID_ARG:       return "invalid argument";
    case BP_ERR_VOLUME:            return "a volume is missing, out of order, or from another archive";
    case BP_ERR_PARTIAL:           return "partial preservation";
    default:                       return "unknown error";
    }
}

/* ---- size / speed / number formatting --------------------------------- */

static void format_speed(double bytes_per_sec, char *buf, size_t bufsize)
{
    (void)bufsize;
    if (bytes_per_sec < 1024.0)
        sprintf(buf, "%.0f bytes/s", bytes_per_sec);
    else if (bytes_per_sec < 1048576.0)
        sprintf(buf, "%.2f KB/s", bytes_per_sec / 1024.0);
    else
        sprintf(buf, "%.2f MB/s", bytes_per_sec / 1048576.0);
}

static void format_size(bp_uint32 bytes, char *buf, size_t bufsize)
{
    (void)bufsize;
    if (bytes < 1024UL)
        sprintf(buf, "%lu bytes", (unsigned long)bytes);
    else if (bytes < 1048576UL)
        sprintf(buf, "%.1f KB", (double)bytes / 1024.0);
    else if (bytes < 1073741824UL)
        sprintf(buf, "%.1f MB", (double)bytes / 1048576.0);
    else
        sprintf(buf, "%.2f GB", (double)bytes / 1073741824.0);
}

static void format_size64(bp_uint64 bytes, char *buf, size_t bufsize)
{
    (void)bufsize;
    if (bytes.hi == 0) {
        format_size(bytes.lo, buf, bufsize);
    } else {
        double d = (double)bytes.lo + (double)bytes.hi * 4294967296.0;
        if (d < 1048576.0)         sprintf(buf, "%.1f KB", d / 1024.0);
        else if (d < 1073741824.0) sprintf(buf, "%.1f MB", d / 1048576.0);
        else                       sprintf(buf, "%.2f GB", d / 1073741824.0);
    }
}

static void format_number(bp_uint32 n, char *buf, size_t bufsize)
{
    char tmp[32];
    int len, i, j, commas;
    sprintf(tmp, "%lu", (unsigned long)n);
    len = (int)strlen(tmp);
    commas = (len - 1) / 3;
    if ((size_t)(len + commas + 1) > bufsize) { strcpy(buf, tmp); return; }
    j = len + commas;
    buf[j] = '\0';
    for (i = len - 1; i >= 0; i--) {
        buf[--j] = tmp[i];
        if (i > 0 && (len - i) % 3 == 0) buf[--j] = ',';
    }
}

/* ---- progress callback ------------------------------------------------- */

static int progress_cb(const bp_progress_t *p, void *user_data)
{
    (void)p; (void)user_data;
    return 0;
}

/* ---- path utilities ---------------------------------------------------- */

static int ends_with_slash(const char *s)
{
    size_t len = strlen(s);
    return len > 0 && s[len - 1] == '/';
}

static int path_join(char *buf, size_t bufsize, const char *dir,
                     const char *name)
{
    size_t dlen = strlen(dir);
    size_t nlen = strlen(name);
    int slash = !ends_with_slash(dir);
    if (dlen + (size_t)slash + nlen + 1 > bufsize)
        return BP_ERR_NAME_TOO_LONG;
    memcpy(buf, dir, dlen);
    if (slash) buf[dlen++] = '/';
    memcpy(buf + dlen, name, nlen + 1);
    return BP_OK;
}

static const char *clean_path(const char *path)
{
    while (path[0] == '.' && path[1] == '/') path += 2;
    return path;
}

/* ---- mkdir -p ---------------------------------------------------------- */

static int mkdirs(const char *path)
{
    char *tmp = (char *)malloc(strlen(path) + 1);
    char *p;
    if (tmp == NULL) return -1;
    strcpy(tmp, path);
    for (p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) { free(tmp); return -1; }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) { free(tmp); return -1; }
    free(tmp);
    return 0;
}

static int mkdirs_for_file(const char *path)
{
    char *tmp = (char *)malloc(strlen(path) + 1);
    char *slash;
    if (tmp == NULL) return -1;
    strcpy(tmp, path);
    slash = strrchr(tmp, '/');
    if (slash != NULL && slash != tmp) {
        *slash = '\0';
        if (mkdirs(tmp) != 0) { free(tmp); return -1; }
    }
    free(tmp);
    return 0;
}

/* ---- block size parser ------------------------------------------------- */

static int g_create_micro;
static target_profile_t g_micro_profile = TARGET_PROFILE_NONE;

static bp_uint32 parse_block_size(const char *s)
{
    bp_uint32 micro_size = bp_micro_small_block_size(s);
    if (micro_size != 0) return micro_size;
    if (strcmp(s, "8k") == 0  || strcmp(s, "8K") == 0)   return BP_BLOCK_8K;
    if (strcmp(s, "16k") == 0 || strcmp(s, "16K") == 0)  return BP_BLOCK_16K;
    if (strcmp(s, "32k") == 0 || strcmp(s, "32K") == 0)  return BP_BLOCK_32K;
    if (strcmp(s, "64k") == 0 || strcmp(s, "64K") == 0)  return BP_BLOCK_64K;
    if (strcmp(s, "256k") == 0|| strcmp(s, "256K") == 0) return BP_BLOCK_256K;
    return 0;
}

static char parse_command_name(const char *s)
{
    if (s == NULL || s[0] == '\0') return '\0';
    if (s[1] == '\0') return s[0];
    if (strcmp(s, "keygen") == 0) return 'K';
    if (strcmp(s, "create") == 0) return 'c';
    if (strcmp(s, "add") == 0) return 'a';
    if (strcmp(s, "extract") == 0) return 'x';
    if (strcmp(s, "list") == 0) return 'l';
    if (strcmp(s, "test") == 0) return 't';
    if (strcmp(s, "info") == 0) return 'i';
    if (strcmp(s, "delete") == 0) return 'd';
#ifdef BOLTPACK_NET
    {
        char nc = bp_net_cli_command(s);
        if (nc) return nc;
    }
#endif
    return '\0';
}

/* ---- macOS metadata helpers ------------------------------------------- */

/*
 * macos_encode_mode_meta: encode Unix-family 2-byte mode payload.
 */
static void macos_encode_mode_meta(unsigned char *buf, bp_uint16 mode)
{
    buf[0] = (unsigned char)(mode & 0xFF);
    buf[1] = (unsigned char)((mode >> 8) & 0xFF);
}

/*
 * macos_encode_classic_meta: encode the 10-byte Classic Mac record shared with
 * the Mac OS 9 frontend.
 *   buf[0..3]   = type code (four bytes as stored in the Finder info)
 *   buf[4..7]   = creator code
 *   buf[8..9]   = Finder flags, big-endian (the same bytes as FinderInfo[8..9])
 * Creation and modification dates are not stored: no reader restores them (the
 * modification time travels in the entry header).
 */
static void macos_encode_classic_meta(unsigned char *buf,
                                      const unsigned char *fi_raw,
                                      bp_uint32 crdate_mac,
                                      bp_uint32 mdate_mac)
{
    (void)crdate_mac; (void)mdate_mac;
    buf[0] = fi_raw[0]; buf[1] = fi_raw[1];
    buf[2] = fi_raw[2]; buf[3] = fi_raw[3];
    buf[4] = fi_raw[4]; buf[5] = fi_raw[5];
    buf[6] = fi_raw[6]; buf[7] = fi_raw[7];
    buf[8] = fi_raw[8]; buf[9] = fi_raw[9];
}

/*
 * macos_decode_mode_meta: extract Unix mode from 2-byte buffer.
 */
static bp_uint16 macos_decode_mode_meta(const unsigned char *buf, int len)
{
    if (len < 2) return 0;
    return (bp_uint16)((unsigned int)buf[0] | ((unsigned int)buf[1] << 8));
}

/*
 * macos_decode_classic_meta: extract Finder info from a 10-byte (Mac OS 9
 * layout) or 18-byte (older layout) record.
 * fi_out must be at least APPLE_FINDERINFO_SIZE (32) bytes; unused bytes
 * are zeroed so setxattr() doesn't leave garbage.
 */
static int macos_decode_classic_meta(const unsigned char *buf, int len,
                                     unsigned char *fi_out)
{
    unsigned int flags;
    if (len != MACOS_CLASSIC_META_SIZE && len < MACOS_CLASSIC_META_SIZE_DATED)
        return -1;
    memset(fi_out, 0, APPLE_FINDERINFO_SIZE);
    /* Type at fi_out[0..3], creator at fi_out[4..7] */
    fi_out[0] = buf[0]; fi_out[1] = buf[1];
    fi_out[2] = buf[2]; fi_out[3] = buf[3];
    fi_out[4] = buf[4]; fi_out[5] = buf[5];
    fi_out[6] = buf[6]; fi_out[7] = buf[7];
    if (len == MACOS_CLASSIC_META_SIZE) {
        /* 10-byte record (Mac OS 9 and this tool): flags are big-endian, as
         * the Finder wants them. */
        fi_out[8] = buf[8];
        fi_out[9] = buf[9];
        return 0;
    }
    /* Older 18-byte record: flags little-endian, then dates, which are not
     * written back into the FinderInfo xattr (the Finder manages them). */
    flags = (unsigned int)buf[8] | ((unsigned int)buf[9] << 8);
    fi_out[8] = (unsigned char)((flags >> 8) & 0xFF);
    fi_out[9] = (unsigned char)(flags & 0xFF);
    return 0;
}

/*
 * macos_has_meaningful_finder_info: return non-zero if the raw 32-byte
 * FinderInfo xattr contains non-trivial data worth preserving (non-zero
 * type, creator, or Finder flags).
 */
static int macos_has_meaningful_finder_info(const unsigned char *fi_raw)
{
    int i;
    /* Type code [0..3], creator [4..7], and flags [8..9]. */
    for (i = 0; i < 10; i++) {
        if (fi_raw[i] != 0) return 1;
    }
    return 0;
}

#ifdef __APPLE__
static int macos_legacy_target_check_source_metadata(const char *path,
                                                     const char *profile)
{
    unsigned char fi_raw[APPLE_FINDERINFO_SIZE];
    ssize_t size;
    size = getxattr(path, XATTR_RESOURCEFORK_NAME, NULL, 0, 0,
                    XATTR_NOFOLLOW);
    if (size > 0) {
        fprintf(stderr,
                "boltpack: %s profile cannot preserve a resource fork: %s\n",
                profile, path);
        return BP_ERR_PARTIAL;
    }
    if (size < 0 && errno != ENOATTR && errno != ENOTSUP) return BP_ERR_IO;
    size = getxattr(path, APPLE_FINDERINFO_XATTR, fi_raw, sizeof(fi_raw), 0,
                    XATTR_NOFOLLOW);
    if (size == APPLE_FINDERINFO_SIZE &&
        macos_has_meaningful_finder_info(fi_raw)) {
        fprintf(stderr,
                "boltpack: %s profile cannot preserve Finder information: %s\n",
                profile, path);
        return BP_ERR_PARTIAL;
    }
    if (size > 0 && size != APPLE_FINDERINFO_SIZE) return BP_ERR_PARTIAL;
    if (size < 0 && errno != ENOATTR && errno != ENOTSUP) return BP_ERR_IO;
    return BP_OK;
}
#endif

static bp_uint32 macos_unix_to_mac_time(time_t unix_time)
{
    unsigned long seconds;
    if (unix_time < (time_t)0) {
        fprintf(stderr,
                "boltpack: warning: pre-1970 Classic Mac date cannot be stored\n");
        return 0;
    }
    seconds = (unsigned long)unix_time;
    if (seconds > 0xFFFFFFFFUL - MAC_EPOCH_DELTA) {
        fprintf(stderr,
                "boltpack: warning: Classic Mac date is outside its 32-bit range\n");
        return 0;
    }
    return (bp_uint32)(seconds + MAC_EPOCH_DELTA);
}

static bp_uint32 macos_stat_creation_time(const struct stat *st)
{
#if defined(st_birthtime)
    return macos_unix_to_mac_time(st->st_birthtime);
#elif defined(st_birthtimespec)
    return macos_unix_to_mac_time(st->st_birthtimespec.tv_sec);
#else
    return macos_unix_to_mac_time(st->st_mtime);
#endif
}

/* Format 6 stores unsigned UTC seconds. Negative and host-unrepresentable
 * values are encoded as unknown rather than narrowed or wrapped. */
static bp_uint64 macos_archive_mtime(time_t value, bp_uint16 *flags)
{
    bp_off_t seconds;
    if (value < (time_t)0) {
        fprintf(stderr,
                "boltpack: warning: pre-1970 modification time cannot be stored\n");
        return bp_u64_from_u32(0);
    }
    seconds = (bp_off_t)value;
    if (seconds < 0 || (time_t)seconds != value) {
        fprintf(stderr,
                "boltpack: warning: modification time is outside the archive range\n");
        return bp_u64_from_u32(0);
    }
    *flags |= BP_ENTRY_FLAG_MTIME_VALID;
    return bp_off_to_u64(seconds);
}

/* ---- add meta / rsrc entries after a data entry ----------------------- */

static int add_mode_meta_entry(bp_archive_t *ar, const char *arcname,
                               bp_uint16 mode)
{
    unsigned char meta_buf[MACOS_MODE_META_SIZE];
    bp_io_t    meta_io;
    rbuf_ctx_t rctx;

    macos_encode_mode_meta(meta_buf, mode);

    rctx.buf  = meta_buf;
    rctx.size = MACOS_MODE_META_SIZE;
    rctx.pos  = 0;
    bp_io_from_rbuf(&meta_io, &rctx);

    return bp_archive_add_entry_ex(ar, arcname, BP_TYPE_META, BP_OS_MACOSX,
                                &meta_io,
                                bp_u64_from_u32(MACOS_MODE_META_SIZE),
                                bp_u64_from_u32(0), 0);
}

static int add_plan9_mode_entry(bp_archive_t *ar, const char *arcname,
                                bp_uint16 mode)
{
    unsigned char bytes[2];
    bp_io_t io;
    rbuf_ctx_t input;
    bytes[0] = (unsigned char)(mode & 0xffU);
    bytes[1] = (unsigned char)((mode >> 8) & 0xffU);
    input.buf = bytes; input.size = 2U; input.pos = 0;
    bp_io_from_rbuf(&io, &input);
    return bp_archive_add_entry_ex(ar, arcname, BP_TYPE_META, BP_OS_PLAN9,
                                   &io, bp_u64_from_u32(2U),
                                   bp_u64_from_u32(0), 0);
}

static int add_classic_meta_entry(bp_archive_t *ar, const char *arcname,
                                  const unsigned char *fi_raw,
                                  bp_uint32 crdate_mac, bp_uint32 mdate_mac)
{
    unsigned char meta_buf[MACOS_CLASSIC_META_SIZE];
    bp_io_t    meta_io;
    rbuf_ctx_t rctx;

    macos_encode_classic_meta(meta_buf, fi_raw, crdate_mac, mdate_mac);

    rctx.buf  = meta_buf;
    rctx.size = MACOS_CLASSIC_META_SIZE;
    rctx.pos  = 0;
    bp_io_from_rbuf(&meta_io, &rctx);

    return bp_archive_add_entry_ex(ar, arcname, BP_TYPE_META, BP_OS_MACOS9,
                                &meta_io,
                                bp_u64_from_u32(MACOS_CLASSIC_META_SIZE),
                                bp_u64_from_u32(0), 0);
}

/* ---- native attribute container: create side ------------------------- */

/* The container is only written for plain macOS archives: target profiles and
 * Interchange Profile 1 describe other readers and keep their own metadata
 * rules. */
static int nattr_create_enabled(const bp_archive_t *ar)
{
    return ar->profile == BP_PROFILE_NONE &&
           !g_target_classic_hfs && !g_target_amiga_68k && !g_target_atari &&
           !g_target_ql && !g_target_riscos && !g_target_x68000 &&
           !g_target_cpm86 && !g_target_dos_family &&
           g_mac_utf8_profile == TARGET_PROFILE_NONE;
}

#ifdef __APPLE__
/* Store the extended attributes of path (other than the resource fork and
 * Finder info, which have their own entries) as one BPNA container entry
 * right after the subject.  Problems with individual attributes are reported
 * on stderr and counted; they never abort the archive.  Only a failure to
 * write the entry itself is returned as an error. */
static int add_native_attrs_entry(bp_archive_t *ar, const char *path,
                                  const char *arcname,
                                  unsigned char subject_type)
{
    ssize_t list_size, got, value_size;
    char *names = NULL;
    unsigned char *payload = NULL;
    unsigned char *value = NULL;
    bp_nattr_builder_t builder;
    char *cursor, *end;
    int rc = BP_OK;
    int tries;

    if (!nattr_create_enabled(ar)) return BP_OK;

    /* Size the name list; a change between the two calls reports ERANGE. */
    list_size = -1;
    for (tries = 0; tries < 3; tries++) {
        list_size = listxattr(path, NULL, 0, XATTR_NOFOLLOW);
        if (list_size <= 0) break;
        names = (char *)malloc((size_t)list_size + 1);
        if (names == NULL) return BP_ERR_NOMEM;
        got = listxattr(path, names, (size_t)list_size, XATTR_NOFOLLOW);
        if (got >= 0) { list_size = got; break; }
        free(names); names = NULL;
        if (errno != ERANGE) { list_size = -1; break; }
        list_size = -1;
    }
    if (list_size < 0) {
        /* ENOTSUP/ENOATTR: the volume has no extended attributes. */
        if (errno != ENOATTR && errno != ENOTSUP && errno != EPERM) {
            fprintf(stderr,
                    "boltpack: warning: cannot list extended attributes of %s: %s\n",
                    path, strerror(errno));
            g_nattr_items_skipped++;
        } else {
            nattr_trace("%s: no extended attribute support (%s)", path,
                        strerror(errno));
        }
        free(names);
        return BP_OK;
    }
    if (list_size == 0) { free(names); return BP_OK; }
    names[list_size] = '\0';

    payload = (unsigned char *)malloc(BP_NATTR_MAX_PAYLOAD);
    value = (unsigned char *)malloc(BP_NATTR_MAX_VALUE + 1UL);
    if (payload == NULL || value == NULL) {
        free(names); free(payload); free(value);
        return BP_ERR_NOMEM;
    }
    bp_nattr_begin(&builder, payload, BP_OS_MACOSX, subject_type);

    end = names + list_size;
    for (cursor = names; cursor < end; cursor += strlen(cursor) + 1) {
        int reserved = nattr_reserved_name(cursor);
        int add_rc;

        if (reserved == 1) {
            nattr_trace("%s: '%s' is carried by its own entry", path, cursor);
            continue;
        }
        if (reserved == 2) {
            nattr_trace("%s: '%s' is system managed, not stored", path, cursor);
            continue;
        }
        value_size = getxattr(path, cursor, NULL, 0, 0, XATTR_NOFOLLOW);
        if (value_size < 0) {
            fprintf(stderr,
                    "boltpack: warning: cannot read attribute '%s' of %s: %s\n",
                    cursor, path, strerror(errno));
            g_nattr_items_skipped++;
            continue;
        }
        if ((unsigned long)value_size > BP_NATTR_MAX_VALUE) {
            fprintf(stderr,
                    "boltpack: warning: attribute '%s' of %s is %lu bytes; "
                    "values over %lu bytes are not stored\n",
                    cursor, path, (unsigned long)value_size,
                    BP_NATTR_MAX_VALUE);
            g_nattr_items_skipped++;
            continue;
        }
        got = value_size == 0 ? 0 :
              getxattr(path, cursor, value, (size_t)value_size, 0,
                       XATTR_NOFOLLOW);
        if (got != value_size) {
            fprintf(stderr,
                    "boltpack: warning: attribute '%s' of %s changed while "
                    "reading (%ld of %ld bytes): %s\n",
                    cursor, path, (long)got, (long)value_size,
                    got < 0 ? strerror(errno) : "size mismatch");
            g_nattr_items_skipped++;
            continue;
        }
        add_rc = bp_nattr_add(&builder, cursor, (unsigned long)strlen(cursor),
                              value, (unsigned long)value_size);
        if (add_rc != BP_NATTR_OK) {
            fprintf(stderr,
                    "boltpack: warning: attribute '%s' of %s not stored: %s\n",
                    cursor, path, bp_nattr_strerror(add_rc));
            g_nattr_items_skipped++;
            continue;
        }
        nattr_trace("%s: stored '%s' (%ld bytes)", path, cursor,
                    (long)value_size);
    }

    if (builder.count > 0) {
        unsigned long length = bp_nattr_finish(&builder);
        bp_io_t io;
        rbuf_ctx_t rctx;
        rctx.buf = payload;
        rctx.size = (bp_uint32)length;
        rctx.pos = 0;
        bp_io_from_rbuf(&io, &rctx);
        rc = bp_archive_add_entry_ex(ar, arcname, BP_TYPE_META,
                                     BP_META_NATIVE_ATTRS, &io,
                                     bp_u64_from_u32((bp_uint32)length),
                                     bp_u64_from_u32(0), 0);
        if (rc != BP_OK) {
            fprintf(stderr,
                    "boltpack: error storing attributes of %s: %s\n", path,
                    bp_strerror(rc));
        } else {
            g_nattr_subjects_stored++;
            g_nattr_items_stored += builder.count;
        }
    }
    free(names); free(payload); free(value);
    return rc;
}
#else
static int add_native_attrs_entry(bp_archive_t *ar, const char *path,
                                  const char *arcname,
                                  unsigned char subject_type)
{
    (void)ar; (void)path; (void)arcname; (void)subject_type;
    return BP_OK;
}
#endif /* __APPLE__ */

/* One-line summary after create/add so that dropped attributes are visible. */
static void nattr_report_create(void)
{
    if (g_nattr_items_stored > 0 && g_verbosity == VERB_DEFAULT)
        printf("native attributes: %lu stored on %lu item%s\n",
               g_nattr_items_stored, g_nattr_subjects_stored,
               g_nattr_subjects_stored == 1 ? "" : "s");
    if (g_nattr_items_skipped > 0)
        fprintf(stderr,
                "boltpack: warning: %lu native attribute%s could not be stored "
                "(see the messages above); the archive is otherwise complete\n",
                g_nattr_items_skipped,
                g_nattr_items_skipped == 1 ? "" : "s");
}

/* ---- recursive add ----------------------------------------------------- */

typedef struct {
    char *path;
    char *arcname;
    char *original_arcname;
    char *symlink_target;
    bp_uint8 entry_type;
    bp_uint64 file_size;
    bp_uint64 mtime;
    bp_uint16 flags;
} add_job_t;

typedef struct {
    add_job_t *items;
    int count;
    int cap;
} add_job_list_t;

#include "../common/micro_target_jobs.h"

static char *dup_string(const char *s)
{
    size_t n = strlen(s) + 1U;
    char *copy = (char *)malloc(n);
    if (copy != NULL) memcpy(copy, s, n);
    return copy;
}

static void free_add_job(add_job_t *job)
{
    free(job->path);
    free(job->arcname);
    free(job->original_arcname);
    free(job->symlink_target);
    memset(job, 0, sizeof(*job));
}

static void free_job_list(add_job_list_t *list)
{
    int i;
    for (i = 0; i < list->count; i++) free_add_job(&list->items[i]);
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static int mac_auto_collect(add_job_list_t *list, const char *path,
                            const char *arcname)
{
    struct stat st;
    add_job_t *job;
    char directory_name[4096];
    const char *name = arcname;
    bp_uint8 type;
    if (lstat(path, &st) != 0) return BP_ERR_IO;
    if (S_ISDIR(st.st_mode)) {
        size_t n = strlen(arcname);
        if (n + 2U > sizeof(directory_name)) return BP_ERR_NAME_TOO_LONG;
        memcpy(directory_name, arcname, n + 1U);
        if (n && directory_name[n - 1U] != '/') {
            directory_name[n++] = '/';
            directory_name[n] = '\0';
        }
        name = directory_name;
        type = BP_TYPE_DIR;
    } else if (S_ISREG(st.st_mode)) type = BP_TYPE_DATA;
    else if (S_ISLNK(st.st_mode)) type = BP_TYPE_SYMLINK;
    else return g_micro_profile == TARGET_PROFILE_NONE ? BP_OK : BP_ERR_INVALID_ARG;
    if (list->count == list->cap) {
        int capacity = list->cap ? list->cap * 2 : 64;
        add_job_t *grown = (add_job_t *)realloc(list->items,
                                               (size_t)capacity * sizeof(*grown));
        if (grown == NULL) return BP_ERR_NOMEM;
        list->items = grown;
        list->cap = capacity;
    }
    job = &list->items[list->count];
    memset(job, 0, sizeof(*job));
    job->path = dup_string(path);
    job->arcname = dup_string(name);
    job->original_arcname = dup_string(name);
    job->entry_type = type;
    job->file_size = bp_off_to_u64((bp_off_t)st.st_size);
    job->flags = BP_ENTRY_FLAG_MODE_VALID | (bp_uint16)(st.st_mode & BP_ENTRY_FLAG_MODE_MASK);
    job->mtime = macos_archive_mtime(st.st_mtime, &job->flags);
    if (!job->path || !job->arcname || !job->original_arcname) {
        free_add_job(job);
        return BP_ERR_NOMEM;
    }
    if (type == BP_TYPE_SYMLINK) {
        char target[4096];
        ssize_t length = readlink(path, target, sizeof(target) - 1U);
        if (length < 0 || (size_t)length >= sizeof(target) - 1U) {
            free_add_job(job);
            return BP_ERR_IO;
        }
        target[length] = '\0';
        job->symlink_target = dup_string(target);
        if (job->symlink_target == NULL) { free_add_job(job); return BP_ERR_NOMEM; }
    }
    list->count++;
    if (type == BP_TYPE_DIR) {
        DIR *dir = opendir(path);
        struct dirent *ent;
        int rc = BP_OK;
        if (dir == NULL) return BP_ERR_IO;
        while ((ent = readdir(dir)) != NULL) {
            char child_path[4096], child_arc[4096];
            if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
            rc = path_join(child_path, sizeof(child_path), path, ent->d_name);
            if (rc == BP_OK) rc = path_join(child_arc, sizeof(child_arc), name, ent->d_name);
            if (rc == BP_OK) rc = mac_auto_collect(list, child_path, child_arc);
            if (rc != BP_OK) break;
        }
        closedir(dir);
        return rc;
    }
    return BP_OK;
}

static int add_path(bp_archive_t *ar, const char *path, const char *arcname);

static int add_directory(bp_archive_t *ar, const char *dir_path,
                         const char *arc_prefix)
{
    DIR *d;
    struct dirent *ent;
    int rc;
    char child_path[4096];
    char child_arc[4096];

    d = opendir(dir_path);
    if (d == NULL) {
        fprintf(stderr, "boltpack: cannot open directory: %s\n", dir_path);
        return BP_ERR_IO;
    }

    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        rc = path_join(child_path, sizeof(child_path), dir_path, ent->d_name);
        if (rc == BP_OK)
            rc = path_join(child_arc, sizeof(child_arc), arc_prefix, ent->d_name);
        if (rc != BP_OK) { closedir(d); return rc; }
        rc = add_path(ar, child_path, child_arc);
        if (rc != BP_OK) { closedir(d); return rc; }
    }
    closedir(d);
    return BP_OK;
}

static int add_path(bp_archive_t *ar, const char *path, const char *arcname)
{
    struct stat st;
    bp_uint16 flags;
    bp_uint64 mtime;
    int rc;

    if (lstat(path, &st) != 0) {
        fprintf(stderr, "boltpack: cannot stat: %s\n", path);
        return BP_ERR_IO;
    }

    if (S_ISDIR(st.st_mode)) {
        char dir_arc[4096];
#ifdef __APPLE__
        if (g_target_cpm86) {
            fprintf(stderr, "boltpack: CP/M-86 profile supports regular files only: %s\n", path);
            return BP_ERR_PARTIAL;
        }
        if (g_target_classic_hfs || g_target_amiga_68k || g_target_atari ||
            g_target_ql || g_target_riscos || g_target_x68000 ||
            g_target_dos_family || g_mac_utf8_profile != TARGET_PROFILE_NONE) {
            rc = macos_legacy_target_check_source_metadata(
                path, mac_legacy_target_label());
            if (rc != BP_OK) return rc;
        }
#endif
        if (ar->micro != NULL) {
            size_t length = strlen(arcname);
            if (ends_with_slash(arcname)) length--;
            if (length >= sizeof dir_arc) return BP_ERR_NAME_TOO_LONG;
            memcpy(dir_arc, arcname, length);
            dir_arc[length] = '\0';
        } else if (!ends_with_slash(arcname))
            snprintf(dir_arc, sizeof(dir_arc), "%s/", arcname);
        else
            snprintf(dir_arc, sizeof(dir_arc), "%s", arcname);

        if (g_verbosity == VERB_DEFAULT)
            printf("   creating: %s\n", dir_arc);

        flags = 0;
        mtime = macos_archive_mtime(st.st_mtime, &flags);
        if (g_mac_utf8_profile != TARGET_PROFILE_NONE)
            flags |= BP_ENTRY_FLAG_MODE_VALID | (bp_uint16)(st.st_mode & BP_ENTRY_FLAG_MODE_MASK);
        rc = bp_archive_add_entry_ex(ar, dir_arc, BP_TYPE_DIR, BP_CREATOR_OS,
                                     NULL, bp_u64_from_u32(0), mtime, flags);
        if (rc != BP_OK) return rc;
        if (g_mac_utf8_profile == TARGET_PROFILE_PLAN9_UTF8) {
            rc = add_plan9_mode_entry(ar, dir_arc, (bp_uint16)(st.st_mode & 0x1ffU));
            if (rc != BP_OK) return rc;
        }

        /* These legacy target profiles have no Unix mode field. */
        if (!g_target_classic_hfs && !g_target_amiga_68k && !g_target_atari &&
            !g_target_ql && !g_target_riscos && !g_target_x68000 &&
            !g_target_dos_family && g_mac_utf8_profile == TARGET_PROFILE_NONE) {
            rc = add_mode_meta_entry(ar, dir_arc,
                                     (bp_uint16)(st.st_mode & 0x1FF));
            if (rc != BP_OK) return rc;
        }

        rc = add_native_attrs_entry(ar, path, dir_arc, BP_TYPE_DIR);
        if (rc != BP_OK) return rc;

        return g_mac_auto_write_jobs ? BP_OK : add_directory(ar, path, dir_arc);

    } else if (S_ISREG(st.st_mode)) {
        FILE      *fp;
        bp_io_t    fio;
        bp_uint64  file_size = bp_off_to_u64((bp_off_t)st.st_size);
        char cpm86_name[BP_CPM86_NAME_SIZE];
        const char *stored_arcname = arcname;
        if (g_target_cpm86) {
            if (!bp_cpm86_project_name(arcname, cpm86_name)) {
                fprintf(stderr, "boltpack: source name is not a flat CP/M-86 8.3 name: %s\n", path);
                return BP_ERR_INVALID_ARG;
            }
            stored_arcname = cpm86_name;
        }
#ifdef __APPLE__
        if (g_target_classic_hfs || g_target_amiga_68k || g_target_atari ||
            g_target_ql || g_target_riscos || g_target_x68000 ||
            g_target_dos_family || g_mac_utf8_profile != TARGET_PROFILE_NONE) {
            rc = macos_legacy_target_check_source_metadata(
                path, mac_legacy_target_label());
            if (rc != BP_OK) return rc;
        }
#endif

        /* -- Data fork ------------------------------------------------- */
        fp = fopen(path, "rb");
        if (fp == NULL) {
            fprintf(stderr, "boltpack: cannot open: %s\n", path);
            return BP_ERR_IO;
        }
        bp_io_from_file(&fio, fp);

        if (g_verbosity == VERB_DEFAULT) {
            printf("compressing: %s", stored_arcname);
            fflush(stdout);
        }

        flags = 0;
        mtime = g_target_cpm86 ? bp_u64_from_u32(0) :
                                 macos_archive_mtime(st.st_mtime, &flags);
        if (g_target_cpm86) flags = 0;
        if (g_mac_utf8_profile != TARGET_PROFILE_NONE)
            flags |= BP_ENTRY_FLAG_MODE_VALID | (bp_uint16)(st.st_mode & BP_ENTRY_FLAG_MODE_MASK);
        rc = bp_archive_add_entry_ex(ar, stored_arcname, BP_TYPE_DATA, BP_CREATOR_OS,
                                     &fio, file_size, mtime, flags);
        if (fclose(fp) != 0 && rc == BP_OK) rc = BP_ERR_IO;
        if (rc != BP_OK) {
            fprintf(stderr, "boltpack: error adding %s: %s\n", path,
                    bp_strerror(rc));
            return rc;
        }
        if (g_verbosity == VERB_DEFAULT) {
            bp_entry_t *e = &ar->entry_list[ar->entries_written - 1];
            bp_uint64 comp = e->compressed_size;
            if (bp_u64_is_zero(comp) || e->method == BP_METHOD_STORED
                || bp_u64_gte(comp, file_size)) {
                char sizebuf[32];
                format_size64(file_size, sizebuf, sizeof(sizebuf));
                printf("  %s (stored)\n", sizebuf);
            } else {
                double orig = (double)file_size.lo + (double)file_size.hi * 4294967296.0;
                double cmp  = (double)comp.lo      + (double)comp.hi      * 4294967296.0;
                double pct  = (orig > 0.0) ? (cmp / orig * 100.0) : 0.0;
                char sizebuf[32];
                format_size64(comp, sizebuf, sizeof(sizebuf));
                printf("  %s (%.0f%%)\n", sizebuf, pct);
            }
        }

        if (ar->micro != NULL) return BP_OK;

        if (g_mac_utf8_profile == TARGET_PROFILE_PLAN9_UTF8) {
            rc = add_plan9_mode_entry(ar, stored_arcname, (bp_uint16)(st.st_mode & 0x1ffU));
            if (rc != BP_OK) return rc;
        }
        /* -- Resource fork --------------------------------------------- */
#ifdef __APPLE__
        {
            ssize_t rsrc_sz = getxattr(path, XATTR_RESOURCEFORK_NAME,
                                       NULL, 0, 0, XATTR_NOFOLLOW);
            if (rsrc_sz > 0 &&
                (g_target_classic_hfs || g_target_amiga_68k || g_target_atari || g_target_ql || g_target_riscos || g_target_x68000 || g_target_cpm86 ||
                 g_target_dos_family || g_mac_utf8_profile != TARGET_PROFILE_NONE)) {
                fprintf(stderr,
                        "boltpack: %s profile cannot preserve a resource fork: %s\n",
                        mac_legacy_target_label(), path);
                return BP_ERR_PARTIAL;
            }
            if (rsrc_sz > 0 && rsrc_sz <= MACOS_RSRC_MAX) {
                unsigned char *rsrc_buf = (unsigned char *)malloc((size_t)rsrc_sz);
                ssize_t got;
                if (rsrc_buf == NULL) return BP_ERR_NOMEM;
                got = getxattr(path, XATTR_RESOURCEFORK_NAME,
                               rsrc_buf, (size_t)rsrc_sz,
                               0, XATTR_NOFOLLOW);
                if (got != rsrc_sz) {
                    free(rsrc_buf);
                    fprintf(stderr,
                            "boltpack: cannot read resource fork completely: %s\n",
                            path);
                    return BP_ERR_IO;
                }
                {
                    bp_io_t rsrc_io;
                    rbuf_ctx_t rctx;
                    rctx.buf = rsrc_buf;
                    rctx.size = (bp_uint32)rsrc_sz;
                    rctx.pos = 0;
                    bp_io_from_rbuf(&rsrc_io, &rctx);
                    rc = bp_archive_add_entry_ex(ar, arcname,
                            BP_TYPE_RSRC, BP_CREATOR_OS, &rsrc_io,
                            bp_u64_from_u32((bp_uint32)rsrc_sz),
                            bp_u64_from_u32(0), 0);
                    if (rc != BP_OK) {
                        free(rsrc_buf);
                        return rc;
                    }
                }
                if (g_verbosity == VERB_DEFAULT) {
                    char sizebuf[32];
                    format_size((bp_uint32)rsrc_sz, sizebuf, sizeof(sizebuf));
                    printf("   rsrc fork: %s  %s\n", arcname, sizebuf);
                }
                free(rsrc_buf);
            } else if (rsrc_sz > MACOS_RSRC_MAX) {
                fprintf(stderr,
                        "boltpack: warning: resource fork exceeds %u-byte capture limit: %s\n",
                        (unsigned int)MACOS_RSRC_MAX, path);
            } else if (rsrc_sz < 0 && errno != ENOATTR && errno != ENOTSUP) {
                fprintf(stderr,
                        "boltpack: warning: cannot inspect resource fork for %s\n",
                        path);
            }
        }
#endif /* __APPLE__ */

        /* -- Unix mode meta -------------------------------------------- */
        if (!g_target_classic_hfs && !g_target_amiga_68k && !g_target_atari && !g_target_ql && !g_target_riscos && !g_target_x68000 && !g_target_cpm86 &&
            !g_target_dos_family && g_mac_utf8_profile == TARGET_PROFILE_NONE) {
            rc = add_mode_meta_entry(ar, arcname,
                                     (bp_uint16)(st.st_mode & 0x1FF));
            if (rc != BP_OK) return rc;
        }

        /* -- Finder info (Classic Mac meta) ----------------------------- */
#ifdef __APPLE__
        {
            unsigned char fi_raw[APPLE_FINDERINFO_SIZE];
            ssize_t fi_sz = getxattr(path, APPLE_FINDERINFO_XATTR,
                                     fi_raw, sizeof(fi_raw), 0, XATTR_NOFOLLOW);
            if (fi_sz == APPLE_FINDERINFO_SIZE
                && macos_has_meaningful_finder_info(fi_raw)) {
                bp_uint32 crdate_mac, mdate_mac;
                if (g_target_classic_hfs || g_target_amiga_68k || g_target_atari || g_target_ql || g_target_riscos || g_target_x68000 || g_target_cpm86 ||
                    g_target_dos_family || g_mac_utf8_profile != TARGET_PROFILE_NONE) {
                    fprintf(stderr,
                            "boltpack: %s profile cannot preserve Finder information: %s\n",
                            mac_legacy_target_label(), path);
                    return BP_ERR_PARTIAL;
                }
                crdate_mac = macos_stat_creation_time(&st);
                mdate_mac  = macos_unix_to_mac_time(st.st_mtime);
                rc = add_classic_meta_entry(ar, arcname, fi_raw,
                                            crdate_mac, mdate_mac);
                if (rc != BP_OK) return rc;
            } else if (fi_sz < 0 && errno != ENOATTR && errno != ENOTSUP) {
                fprintf(stderr,
                        "boltpack: warning: cannot inspect Finder info for %s\n",
                        path);
            } else if (fi_sz > 0 && fi_sz != APPLE_FINDERINFO_SIZE) {
                fprintf(stderr,
                        "boltpack: warning: unsupported Finder info size for %s\n",
                        path);
            }
        }
#endif /* __APPLE__ */

        /* -- Other extended attributes (native attribute container) ----- */
        return add_native_attrs_entry(ar, path, arcname, BP_TYPE_DATA);

    } else if (S_ISLNK(st.st_mode)) {
        char target[4096];
        ssize_t tlen;
        bp_io_t dummy_io;
        FILE *tmp;

        tlen = readlink(path, target, sizeof(target) - 1);
        if (tlen < 0) {
            fprintf(stderr, "boltpack: cannot read symlink: %s\n", path);
            return BP_ERR_IO;
        }
        target[tlen] = '\0';

        tmp = tmpfile();
        if (tmp == NULL) return BP_ERR_IO;
        fwrite(target, 1, (size_t)tlen, tmp);
        rewind(tmp);
        bp_io_from_file(&dummy_io, tmp);

        if (g_verbosity == VERB_DEFAULT)
            printf("    linking: %s -> %s\n", arcname, target);

        flags = 0;
        mtime = macos_archive_mtime(st.st_mtime, &flags);
        rc = bp_archive_add_entry_ex(ar, arcname, BP_TYPE_SYMLINK,
                                     BP_CREATOR_OS, &dummy_io,
                                     bp_u64_from_u32((bp_uint32)tlen),
                                     mtime, flags);
        if (fclose(tmp) != 0 && rc == BP_OK) rc = BP_ERR_IO;
        if (rc != BP_OK)
            fprintf(stderr, "boltpack: error adding %s: %s\n", path,
                    bp_strerror(rc));
        return rc;
    }

    return BP_OK;
}

/* ---- list callback ----------------------------------------------------- */

typedef struct {
    bp_uint32 file_count;
    bp_uint32 dir_count;
    bp_uint64 total_orig;
    bp_uint64 total_comp;
} list_ctx_t;

static int list_cb(const bp_entry_t *entry, void *user_data)
{
    list_ctx_t *ctx = (list_ctx_t *)user_data;
    const char *type_str;
    char orig_buf[32], comp_buf[32];

    switch (entry->entry_type) {
    case BP_TYPE_DATA:    type_str = "DATA"; break;
    case BP_TYPE_RSRC:    type_str = "RSRC"; break;
    case BP_TYPE_META:
        type_str = entry->platform == BP_META_NATIVE_ATTRS ? "ATTR" : "META";
        break;
    case BP_TYPE_SYMLINK: type_str = "LINK"; break;
    case BP_TYPE_DIR:     type_str = "DIR "; break;
    default:              type_str = "??? "; break;
    }

    if (entry->entry_type == BP_TYPE_DIR)
        ctx->dir_count++;
    else if (entry->entry_type == BP_TYPE_DATA ||
             entry->entry_type == BP_TYPE_SYMLINK)
        ctx->file_count++;
    ctx->total_orig = bp_u64_add(ctx->total_orig, entry->original_size);
    ctx->total_comp = bp_u64_add(ctx->total_comp, entry->compressed_size);

    format_number(bp_u64_to_u32(entry->original_size),  orig_buf, sizeof(orig_buf));
    format_number(bp_u64_to_u32(entry->compressed_size), comp_buf, sizeof(comp_buf));
    printf("%10s %10s  %s  %s\n", orig_buf, comp_buf, type_str, entry->name);
    return 0;
}

/* ---- extract callbacks ------------------------------------------------- */

typedef struct {
    char       *path;
    bp_uint16   mode;
    int         mode_valid;
    bp_uint64   mtime;
    int         mtime_valid;
    dev_t       device;
    ino_t       inode;
    int         identity_valid;
} mac_dir_restore_t;

typedef struct {
    bp_io_t     io;               /* MUST be first */
    int         parent_fd;
    char        destination[4096];
    char        temporary[64];
    int         staged;
} mac_extract_output_t;

typedef struct {
    const char *out_dir;
    int         force;
    int         dry_run;
    bp_uint32   file_count;
    bp_uint32   dir_count;
    bp_uint32   unsafe_count;  /* entries skipped for unsafe names/targets */
    bp_uint32   partial_count;
    int         open_error;
    int         root_fd;
    bp_uint8    subject_type;
    int         subject_succeeded;
    int         subject_fd;
    dev_t       subject_device;
    ino_t       subject_inode;
    int         subject_identity_valid;
    char        subject_name[4096];
    int         pending_file_mode_valid;
    bp_uint16   pending_file_mode;
    char        pending_file_path[4096];
    mac_dir_restore_t *directories;
    bp_uint32   directory_count;
    int         slash_warned;  /* printed the leading-'/' warning once */
} extract_ctx_t;

#define MACOS_DIR_QUEUE_MAX 256
#define MACOS_NAME_PREFLIGHT_MAX 65535

typedef struct {
    char *key;
    bp_uint8 type;
} mac_name_key_t;

typedef struct {
    mac_name_key_t *items;
    bp_uint32 count;
    bp_uint32 physical_count;
    int error;
    const char *out_dir;
} mac_name_preflight_t;

static int extract_ctx_init(extract_ctx_t *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->root_fd = -1;
    ctx->subject_fd = -1;
    ctx->directories = (mac_dir_restore_t *)calloc(
        MACOS_DIR_QUEUE_MAX, sizeof(mac_dir_restore_t));
    return ctx->directories != NULL ? BP_OK : BP_ERR_NOMEM;
}

static int extract_path_join(char *path, size_t cap, const char *dir,
                             const char *name)
{
    size_t dlen = strlen(dir);
    size_t nlen = strlen(name);
    int slash = dlen != 0 && dir[dlen - 1] != '/';
    if (dlen + (size_t)slash + nlen + 1 > cap) return BP_ERR_NAME_TOO_LONG;
    memcpy(path, dir, dlen);
    if (slash) path[dlen++] = '/';
    memcpy(path + dlen, name, nlen + 1);
    return BP_OK;
}

/* macOS's default volumes ignore case and canonical Unicode differences.
 * Normalize and fold the archive path before collision checks; this is
 * deliberately conservative on case-sensitive volumes too. */
static char *extract_name_key(const char *name)
{
#ifdef __APPLE__
    CFStringRef source;
    CFMutableStringRef folded;
    CFIndex length, max_bytes;
    char *key;
    source = CFStringCreateWithCString(kCFAllocatorDefault, name,
                                       kCFStringEncodingUTF8);
    if (source == NULL) return NULL;
    folded = CFStringCreateMutableCopy(kCFAllocatorDefault, 0, source);
    CFRelease(source);
    if (folded == NULL) return NULL;
    CFStringNormalize(folded, kCFStringNormalizationFormD);
    CFStringFold(folded, kCFCompareCaseInsensitive, NULL);
    CFStringNormalize(folded, kCFStringNormalizationFormD);
    length = CFStringGetLength(folded);
    max_bytes = CFStringGetMaximumSizeForEncoding(length,
                                                   kCFStringEncodingUTF8);
    if (max_bytes < 0 || max_bytes > 16384) {
        CFRelease(folded);
        return NULL;
    }
    key = (char *)malloc((size_t)max_bytes + 1);
    if (key == NULL || !CFStringGetCString(folded, key, max_bytes + 1,
                                           kCFStringEncodingUTF8)) {
        free(key);
        CFRelease(folded);
        return NULL;
    }
    CFRelease(folded);
    return key;
#else
    char *key = (char *)malloc(strlen(name) + 1);
    size_t i;
    if (key == NULL) return NULL;
    strcpy(key, name);
    for (i = 0; key[i] != '\0'; i++)
        if (key[i] >= 'A' && key[i] <= 'Z')
            key[i] = (char)(key[i] - 'A' + 'a');
    return key;
#endif
}

static int mac_name_key_compare(const void *left, const void *right)
{
    const mac_name_key_t *a = (const mac_name_key_t *)left;
    const mac_name_key_t *b = (const mac_name_key_t *)right;
    return strcmp(a->key, b->key);
}

static int mac_name_key_find(const mac_name_key_t *items, bp_uint32 count,
                             const char *key)
{
    bp_uint32 lo = 0, hi = count;
    while (lo < hi) {
        bp_uint32 mid = lo + (hi - lo) / 2;
        int cmp = strcmp(items[mid].key, key);
        if (cmp == 0) return (int)mid;
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    return -1;
}

static int mac_name_preflight_cb(const bp_entry_t *entry, void *user_data)
{
    mac_name_preflight_t *pre = (mac_name_preflight_t *)user_data;
    const char *name;
    size_t n, component = 0;
    char full_path[4096];
    char *key;
    mac_name_key_t *item;

    pre->physical_count++;
    if (pre->physical_count > MACOS_NAME_PREFLIGHT_MAX) {
        pre->error = BP_ERR_OVERFLOW;
        return 1;
    }
    if (entry->entry_type != BP_TYPE_DATA && entry->entry_type != BP_TYPE_DIR &&
        entry->entry_type != BP_TYPE_SYMLINK) return 0;
    name = entry->name;
    while (*name == '/') name++;
    if (!bp_name_is_safe(name)) { pre->error = BP_ERR_INVALID_ARG; return 1; }
    n = strlen(name);
    if (n == 0 || n >= sizeof(full_path)) {
        pre->error = BP_ERR_NAME_TOO_LONG;
        return 1;
    }
    if (pre->out_dir != NULL) {
        if (extract_path_join(full_path, sizeof(full_path), pre->out_dir,
                              name) != BP_OK) {
            pre->error = BP_ERR_NAME_TOO_LONG;
            return 1;
        }
    } else strcpy(full_path, name);
#ifdef PATH_MAX
    if (strlen(full_path) >= PATH_MAX) {
        pre->error = BP_ERR_NAME_TOO_LONG;
        return 1;
    }
#endif
    {
        size_t i;
        for (i = 0; i <= n; i++) {
            if (name[i] == '/' || name[i] == '\0') {
#ifdef NAME_MAX
                if (component > NAME_MAX) {
                    pre->error = BP_ERR_NAME_TOO_LONG;
                    return 1;
                }
#endif
                component = 0;
            } else component++;
        }
    }
    if (pre->count >= MACOS_NAME_PREFLIGHT_MAX) {
        pre->error = BP_ERR_OVERFLOW;
        return 1;
    }
    key = extract_name_key(name);
    if (key == NULL) { pre->error = BP_ERR_NOMEM; return 1; }
    if (entry->entry_type == BP_TYPE_DIR) {
        size_t key_len = strlen(key);
        if (key_len != 0 && key[key_len - 1] == '/') key[key_len - 1] = '\0';
    }
    item = &pre->items[pre->count++];
    item->key = key;
    item->type = entry->entry_type;
    return 0;
}

static int extract_preflight(const bp_volume_source_t *src, const char *out_dir)
{
    mac_name_preflight_t pre;
    bp_uint32 i;
    int rc;
    memset(&pre, 0, sizeof(pre));
    pre.out_dir = out_dir;
    pre.items = (mac_name_key_t *)calloc(MACOS_NAME_PREFLIGHT_MAX,
                                         sizeof(mac_name_key_t));
    if (pre.items == NULL) return BP_ERR_NOMEM;
    rc = cli_list_volumes(src, mac_name_preflight_cb, &pre);
    if (pre.error != 0) rc = pre.error;
    if (rc == BP_OK) {
        qsort(pre.items, pre.count, sizeof(mac_name_key_t),
              mac_name_key_compare);
        for (i = 1; i < pre.count; i++) {
            if (strcmp(pre.items[i - 1].key, pre.items[i].key) == 0) {
                fprintf(stderr,
                        "boltpack: destination name collision after case/Unicode mapping\n");
                rc = BP_ERR_INVALID_ARG;
                break;
            }
        }
        for (i = 0; rc == BP_OK && i < pre.count; i++) {
            char prefix[4096];
            char *slash;
            size_t n = strlen(pre.items[i].key);
            if (n >= sizeof(prefix)) { rc = BP_ERR_NAME_TOO_LONG; break; }
            strcpy(prefix, pre.items[i].key);
            for (slash = strchr(prefix, '/'); slash != NULL;
                 slash = strchr(slash + 1, '/')) {
                int parent;
                *slash = '\0';
                parent = mac_name_key_find(pre.items, pre.count, prefix);
                *slash = '/';
                if (parent >= 0 && pre.items[parent].type != BP_TYPE_DIR) {
                    fprintf(stderr,
                            "boltpack: file/directory path conflict after macOS name mapping\n");
                    rc = BP_ERR_INVALID_ARG;
                    break;
                }
            }
        }
    }
    for (i = 0; i < pre.count; i++) free(pre.items[i].key);
    free(pre.items);
    return rc;
}

/* Writer-side macOS profile check. Reuse the same native case and Unicode
 * equivalence and path limits as extraction, now against the complete staged
 * archive after create/add has collected every source entry. */
static int mac_target_profile_preflight(const bp_archive_t *archive)
{
    mac_name_preflight_t pre;
    bp_uint32 i;
    int rc = BP_OK;
    memset(&pre, 0, sizeof(pre));
    pre.items = (mac_name_key_t *)calloc(MACOS_NAME_PREFLIGHT_MAX,
                                         sizeof(mac_name_key_t));
    if (pre.items == NULL) return BP_ERR_NOMEM;
    for (i = 0; i < archive->entries_written; i++) {
        if (mac_name_preflight_cb(&archive->entry_list[i], &pre) != 0) {
            rc = pre.error != BP_OK ? pre.error : BP_ERR_INVALID_ARG;
            break;
        }
    }
    if (rc == BP_OK) {
        qsort(pre.items, pre.count, sizeof(mac_name_key_t),
              mac_name_key_compare);
        for (i = 1; i < pre.count; i++) {
            if (strcmp(pre.items[i - 1].key, pre.items[i].key) == 0) {
                fprintf(stderr,
                        "boltpack: macOS target profile found a case/Unicode name collision\n");
                rc = BP_ERR_INVALID_ARG;
                break;
            }
        }
        for (i = 0; rc == BP_OK && i < pre.count; i++) {
            char prefix[4096];
            char *slash;
            size_t n = strlen(pre.items[i].key);
            if (n >= sizeof(prefix)) { rc = BP_ERR_NAME_TOO_LONG; break; }
            strcpy(prefix, pre.items[i].key);
            for (slash = strchr(prefix, '/'); slash != NULL;
                 slash = strchr(slash + 1, '/')) {
                int parent;
                *slash = '\0';
                parent = mac_name_key_find(pre.items, pre.count, prefix);
                *slash = '/';
                if (parent >= 0 && pre.items[parent].type != BP_TYPE_DIR) {
                    fprintf(stderr,
                            "boltpack: macOS target profile found a file/directory path conflict\n");
                    rc = BP_ERR_INVALID_ARG;
                    break;
                }
            }
        }
    }
    for (i = 0; i < pre.count; i++) free(pre.items[i].key);
    free(pre.items);
    return rc;
}

/* Legacy targets project UTF-8 paths to a single-byte namespace, apply that
 * filesystem's case map, and enforce smaller component/path limits. */
static int mac_dos_component_83(const char *component, size_t length)
{
    size_t stem = 0, extension = 0, i;
    char reserved[9];
    if (length == 0 || component[length - 1U] == ' ' ||
        component[length - 1U] == '.') return 0;
    while (stem < length && component[stem] != '.') stem++;
    if (stem == 0 || stem > 8U) return 0;
    if (stem < length) {
        if (stem + 1U == length) return 0;
        extension = length - stem - 1U;
        if (extension > 3U ||
            memchr(component + stem + 1U, '.', extension) != NULL) return 0;
    }
    for (i = 0; i < length; i++) {
        unsigned char c = (unsigned char)component[i];
        if (c == '.') continue;
        if (c < 0x20U || c == 0x7FU) return 0;
        if (c >= 0x80U) continue;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || strchr("$%'-_@~`!(){}^#&", c)))
            return 0;
    }
    if (stem <= 4U) {
        for (i = 0; i < stem; i++) {
            unsigned char c = (unsigned char)component[i];
            if (c >= 0x80U) return 1;
            reserved[i] = (char)(c >= 'a' && c <= 'z'
                               ? c - 'a' + 'A' : c);
        }
        reserved[stem] = '\0';
        if (strcmp(reserved, "CON") == 0 || strcmp(reserved, "PRN") == 0 ||
            strcmp(reserved, "AUX") == 0 || strcmp(reserved, "NUL") == 0 ||
            (stem == 4U && reserved[3] >= '1' && reserved[3] <= '9' &&
             (memcmp(reserved, "COM", 3) == 0 ||
              memcmp(reserved, "LPT", 3) == 0))) return 0;
    }
    return 1;
}

static int mac_legacy_name_profile_preflight(const bp_archive_t *archive,
                                             int codepage,
                                             size_t max_component,
                                             size_t max_path,
                                             const char *profile,
                                             int allow_amiga_metadata,
                                             int allow_dos_metadata,
                                             int dos_83,
                                             bp_uint8 allowed_native_metadata)
{
    mac_name_preflight_t pre;
    bp_uint32 i;
    int rc = BP_OK;
    memset(&pre, 0, sizeof(pre));
    pre.items = (mac_name_key_t *)calloc(MACOS_NAME_PREFLIGHT_MAX,
                                         sizeof(mac_name_key_t));
    if (pre.items == NULL) return BP_ERR_NOMEM;
    for (i = 0; i < archive->entries_written; i++) {
        const bp_entry_t *entry = &archive->entry_list[i];
        char native[4096];
        char folded[4096];
        const char *name = entry->name;
        size_t component = 0;
        size_t n;
        size_t j;
        size_t component_start = 0;
        int conv;

        if (allow_amiga_metadata && entry->entry_type == BP_TYPE_META &&
            entry->platform == BP_OS_AMIGA_68K)
            continue;
        if (allow_dos_metadata && entry->entry_type == BP_TYPE_META &&
            (entry->platform == BP_META_PORTABLE ||
             entry->platform == allowed_native_metadata))
            continue;
        if (entry->entry_type != BP_TYPE_DATA &&
            entry->entry_type != BP_TYPE_DIR) {
            fprintf(stderr,
                    "boltpack: %s profile refuses unsupported links, resource forks, and metadata entries\n",
                    profile);
            rc = BP_ERR_PARTIAL;
            break;
        }
        if (entry->original_size.hi != 0 ||
            entry->original_size.lo > 0x7FFFFFFFUL) {
            fprintf(stderr,
                    "boltpack: %s profile file exceeds signed 32-bit I/O limit: %s\n",
                    profile, name);
            rc = BP_ERR_OVERFLOW;
            break;
        }
        if (name[0] == '/' || !bp_name_is_safe(name)) {
            rc = BP_ERR_INVALID_ARG;
            break;
        }
        conv = bp_utf8_to_local(name, native, (int)sizeof(native), codepage);
        if (conv != 0) {
            fprintf(stderr,
                    "boltpack: %s profile name is not exactly representable in its target encoding: %s\n",
                    profile, name);
            rc = conv == BP_CP_NO_SPACE ? BP_ERR_NAME_TOO_LONG :
                 BP_ERR_INVALID_ARG;
            break;
        }
        n = strlen(native);
        if (entry->entry_type == BP_TYPE_DIR && n > 0 &&
            native[n - 1] == '/')
            native[--n] = '\0';
        if (n == 0 || n > max_path) {
            rc = BP_ERR_NAME_TOO_LONG;
            break;
        }
        for (j = 0; j <= n; j++) {
            unsigned char ch = (unsigned char)native[j];
            if (ch == '/' || ch == '\0') {
                if (dos_83 &&
                    !mac_dos_component_83(native + component_start,
                                          j - component_start)) {
                    fprintf(stderr,
                            "boltpack: %s profile has an illegal 8.3 component: %s\n",
                            profile, name);
                    rc = BP_ERR_INVALID_ARG;
                    break;
                }
                if (component == 0 || component > max_component) {
                    fprintf(stderr,
                            "boltpack: %s profile component is empty or exceeds %lu target bytes: %s\n",
                            profile, (unsigned long)max_component, name);
                    rc = BP_ERR_NAME_TOO_LONG;
                    break;
                }
                if ((component == 1 && native[j - 1] == '.') ||
                    (component == 2 && native[j - 2] == '.' &&
                     native[j - 1] == '.')) {
                    rc = BP_ERR_INVALID_ARG;
                    break;
                }
                component = 0;
                component_start = j + 1U;
            } else {
                if (ch < 0x20 || ch == 0x7F || ch == ':' || ch == '\\') {
                    fprintf(stderr,
                            "boltpack: %s profile name contains a forbidden character: %s\n",
                            profile, name);
                    rc = BP_ERR_INVALID_ARG;
                    break;
                }
                component++;
            }
        }
        if (rc != BP_OK) break;
        if (bp_local_casefold(native, folded, (int)sizeof(folded),
                              codepage) != 0) {
            rc = BP_ERR_INVALID_ARG;
            break;
        }
        if (pre.count >= MACOS_NAME_PREFLIGHT_MAX) {
            rc = BP_ERR_OVERFLOW;
            break;
        }
        pre.items[pre.count].key = (char *)malloc(strlen(folded) + 1);
        if (pre.items[pre.count].key == NULL) {
            rc = BP_ERR_NOMEM;
            break;
        }
        strcpy(pre.items[pre.count].key, folded);
        pre.items[pre.count].type = entry->entry_type;
        pre.count++;
    }
    if (rc == BP_OK) {
        qsort(pre.items, pre.count, sizeof(mac_name_key_t),
              mac_name_key_compare);
        for (i = 1; i < pre.count; i++) {
            if (strcmp(pre.items[i - 1].key, pre.items[i].key) == 0) {
                fprintf(stderr,
                        "boltpack: %s profile found a target case-fold collision\n",
                        profile);
                rc = BP_ERR_INVALID_ARG;
                break;
            }
        }
        for (i = 0; rc == BP_OK && i < pre.count; i++) {
            char prefix[4096];
            char *slash;
            size_t len = strlen(pre.items[i].key);
            if (len >= sizeof(prefix)) { rc = BP_ERR_NAME_TOO_LONG; break; }
            strcpy(prefix, pre.items[i].key);
            for (slash = strchr(prefix, '/'); slash != NULL;
                 slash = strchr(slash + 1, '/')) {
                int parent;
                *slash = '\0';
                parent = mac_name_key_find(pre.items, pre.count, prefix);
                *slash = '/';
                if (parent >= 0 && pre.items[parent].type != BP_TYPE_DIR) {
                    fprintf(stderr,
                            "boltpack: %s profile found a file/directory path conflict\n",
                            profile);
                    rc = BP_ERR_INVALID_ARG;
                    break;
                }
            }
        }
    }
    for (i = 0; i < pre.count; i++) free(pre.items[i].key);
    free(pre.items);
    return rc;
}

/* QDOS flattens archive path separators into underscores. Validate the exact
 * Latin-1 projection and register the projected names so a flat QL filename
 * cannot alias a nested archive path (for example foo_bar and foo/bar). */
static int mac_ql_profile_preflight(const bp_archive_t *archive)
{
    mac_name_preflight_t pre;
    bp_uint32 i, j;
    int rc = BP_OK;
    memset(&pre, 0, sizeof(pre));
    pre.items = (mac_name_key_t *)calloc(MACOS_NAME_PREFLIGHT_MAX,
                                         sizeof(mac_name_key_t));
    if (pre.items == NULL) return BP_ERR_NOMEM;
    for (i = 0; i < archive->entries_written; i++) {
        const bp_entry_t *entry = &archive->entry_list[i];
        char local[256], projected[256], folded[256];
        size_t length, component_scan_length, start;
        if (entry->entry_type != BP_TYPE_DATA &&
            entry->entry_type != BP_TYPE_DIR) {
            fprintf(stderr,
                    "boltpack: Sinclair QL profile refuses links, metadata, and special entries: %s\n",
                    entry->name);
            rc = BP_ERR_PARTIAL;
            break;
        }
        if (entry->entry_type == BP_TYPE_DATA &&
            (entry->original_size.hi != 0 ||
             entry->original_size.lo > 0x7FFFFFFFUL)) {
            fprintf(stderr,
                    "boltpack: Sinclair QL file exceeds signed 32-bit I/O limit: %s\n",
                    entry->name);
            rc = BP_ERR_OVERFLOW;
            break;
        }
        if (entry->name[0] == '/' || !bp_name_is_safe(entry->name) ||
            bp_utf8_to_local(entry->name, local, (int)sizeof(local),
                             BP_CP_8859_1) != 0) {
            fprintf(stderr,
                    "boltpack: Sinclair QL profile name is unsafe or not representable in Latin-1: %s\n",
                    entry->name);
            rc = BP_ERR_PARTIAL;
            break;
        }
        length = strlen(local);
        if (entry->entry_type == BP_TYPE_DIR && length != 0 &&
            local[length - 1U] == '/')
            local[--length] = '\0';
        if (length == 0 || length > 36U) {
            fprintf(stderr,
                    "boltpack: Sinclair QL relative path is empty or exceeds 36 bytes: %s\n",
                    entry->name);
            rc = BP_ERR_NAME_TOO_LONG;
            break;
        }
        component_scan_length = length;
        for (start = 0, j = 0; j <= component_scan_length; j++) {
            if (j == component_scan_length || local[j] == '/') {
                size_t component_length = j - start;
                size_t k;
                if (component_length == 0 ||
                    (component_length == 1U && local[start] == '.') ||
                    (component_length == 2U && local[start] == '.' &&
                     local[start + 1U] == '.')) {
                    fprintf(stderr,
                            "boltpack: Sinclair QL profile has an empty or dot path component: %s\n",
                            entry->name);
                    rc = BP_ERR_INVALID_ARG;
                    break;
                }
                for (k = start; k < j; k++) {
                    unsigned char c = (unsigned char)local[k];
                    if (c < 0x20U || c == 0x7FU || c == ':' || c == '\\') {
                        fprintf(stderr,
                                "boltpack: Sinclair QL profile contains a control, colon, or backslash: %s\n",
                                entry->name);
                        rc = BP_ERR_INVALID_ARG;
                        break;
                    }
                }
                if (rc != BP_OK) break;
                start = j + 1U;
            }
        }
        if (rc != BP_OK) break;
        for (j = 0; j < length; j++)
            projected[j] = local[j] == '/' ? '_' : local[j];
        projected[length] = '\0';
        if (bp_local_casefold(projected, folded, (int)sizeof(folded),
                              BP_CP_8859_1) != 0) {
            rc = BP_ERR_INVALID_ARG;
            break;
        }
        if (pre.count >= MACOS_NAME_PREFLIGHT_MAX) {
            rc = BP_ERR_OVERFLOW;
            break;
        }
        pre.items[pre.count].key = (char *)malloc(strlen(folded) + 1U);
        if (pre.items[pre.count].key == NULL) {
            rc = BP_ERR_NOMEM;
            break;
        }
        strcpy(pre.items[pre.count].key, folded);
        pre.items[pre.count].type = entry->entry_type;
        pre.count++;
    }
    if (rc == BP_OK) {
        qsort(pre.items, pre.count, sizeof(mac_name_key_t),
              mac_name_key_compare);
        for (i = 1; i < pre.count; i++) {
            if (strcmp(pre.items[i - 1U].key, pre.items[i].key) == 0) {
                fprintf(stderr,
                        "boltpack: Sinclair QL projected name collision\n");
                rc = BP_ERR_INVALID_ARG;
                break;
            }
        }
    }
    for (i = 0; i < pre.count; i++) free(pre.items[i].key);
    free(pre.items);
    return rc;
}

/* FileCore uses periods as directory syntax. Keep archive slash boundaries,
 * but reject literal periods and other reserved RISC OS component bytes. */
static int mac_riscos_profile_preflight(const bp_archive_t *archive)
{
    bp_uint32 i;
    int rc = mac_legacy_name_profile_preflight(
        archive, BP_CP_8859_1, 10U, 255U, "RISC OS", 0, 0, 0, 0);
    if (rc != BP_OK) return rc;
    for (i = 0; i < archive->entries_written; i++) {
        const bp_entry_t *entry = &archive->entry_list[i];
        char local[256];
        size_t length, j;
        if (entry->entry_type != BP_TYPE_DATA &&
            entry->entry_type != BP_TYPE_DIR) continue;
        if (bp_utf8_to_local(entry->name, local, (int)sizeof(local),
                             BP_CP_8859_1) != 0) return BP_ERR_INVALID_ARG;
        length = strlen(local);
        if (entry->entry_type == BP_TYPE_DIR && length != 0 &&
            local[length - 1U] == '/') length--;
        for (j = 0; j < length; j++) {
            unsigned char c = (unsigned char)local[j];
            if (c == '.' || c == '*' || c == '#' || c == '$' || c == '%' ||
                c == '&' || c == '@' || c == '"' || c == '|' || c == '^') {
                fprintf(stderr,
                        "boltpack: RISC OS profile component contains reserved FileCore syntax: %s\n",
                        entry->name);
                return BP_ERR_INVALID_ARG;
            }
        }
    }
    return BP_OK;
}

static int mac_classic_hfs_profile_preflight(const bp_archive_t *archive)
{
    return mac_legacy_name_profile_preflight(archive, BP_CP_MACROMAN,
                                             31U, 255U, "Classic HFS", 0,
                                             0, 0, 0);
}

static int mac_amiga_profile_preflight(const bp_archive_t *archive)
{
    return mac_legacy_name_profile_preflight(archive, BP_CP_8859_1,
                                             30U, 255U, "AmigaOS 68k", 1,
                                             0, 0, 0);
}

static int mac_atari_profile_preflight(const bp_archive_t *archive)
{
    bp_atari_name_set_t names;
    bp_posix_preflight_t paths;
    bp_uint32 i;
    int rc = BP_OK;

    memset(&names, 0, sizeof(names));
    memset(&paths, 0, sizeof(paths));
    if (archive->block_size > BP_BLOCK_16K ||
        (archive->method != BP_METHOD_STORED &&
         archive->method != BP_METHOD_BOLTLITE) ||
        archive->entries_written > BP_ATARI_PATH_MAX_ENTRIES) {
        fprintf(stderr, "boltpack: Atari ST profile exceeds codec, block, or entry limits\n");
        rc = BP_ERR_UNSUPPORTED_METHOD;
        goto mac_atari_done;
    }
    for (i = 0; i < archive->entries_written; i++) {
        const bp_entry_t *entry = &archive->entry_list[i];
        char local[BP_ATARI_GEMDOS_PATH_MAX + 2U];
        char key[BP_ATARI_GEMDOS_PATH_MAX + 1U];
        unsigned int key_length;
        int is_directory;

        if (entry->entry_type == BP_TYPE_META) {
            if (entry->platform == BP_META_PORTABLE ||
                entry->platform == BP_OS_ATARI) continue;
            fprintf(stderr,
                    "boltpack: Atari ST profile refuses foreign metadata: %s\n",
                    entry->name);
            rc = BP_ERR_PARTIAL;
            goto mac_atari_done;
        }
        if (entry->entry_type != BP_TYPE_DATA &&
            entry->entry_type != BP_TYPE_DIR) {
            fprintf(stderr,
                    "boltpack: Atari ST profile does not support this entry type: %s\n",
                    entry->name);
            rc = BP_ERR_PARTIAL;
            goto mac_atari_done;
        }
        if (entry->entry_type == BP_TYPE_DATA &&
            (entry->original_size.hi != 0 ||
             entry->original_size.lo > 0x7FFFFFFFUL)) {
            fprintf(stderr,
                    "boltpack: Atari ST profile file exceeds signed-I/O limit: %s\n",
                    entry->name);
            rc = BP_ERR_OVERFLOW;
            goto mac_atari_done;
        }
        if (bp_utf8_to_local(entry->name, local, sizeof(local),
                             BP_CP_ATARIST) != 0 ||
            bp_atari_project_name(local, entry->entry_type == BP_TYPE_DIR,
                                  key, sizeof(key), &key_length) != BP_OK) {
            fprintf(stderr,
                    "boltpack: name is outside the Atari GEMDOS 8.3 profile: %s\n",
                    entry->name);
            rc = BP_ERR_INVALID_ARG;
            goto mac_atari_done;
        }
        rc = bp_atari_name_set_add(&names, key, key_length);
        if (rc != BP_OK) {
            fprintf(stderr,
                    "boltpack: Atari ST projected name collision or index limit: %s\n",
                    entry->name);
            goto mac_atari_done;
        }
        is_directory = entry->entry_type == BP_TYPE_DIR;
        for (key_length = 0; key_length < strlen(key); key_length++)
            if (key[key_length] == '\\') key[key_length] = '/';
        rc = bp_posix_preflight_add(&paths, key, strlen(key), is_directory);
        if (rc != BP_OK) goto mac_atari_done;
    }
    rc = bp_posix_preflight_finish(&paths);
    if (rc != BP_OK)
        fprintf(stderr, "boltpack: Atari ST profile has a file/directory path conflict\n");

mac_atari_done:
    bp_atari_name_set_free(&names);
    bp_posix_preflight_free(&paths);
    return rc;
}

#define MAC_DOS_PROFILE_NONE           0
#define MAC_DOS_PROFILE_CP850_83       1
#define MAC_DOS_PROFILE_CP437_83       2
#define MAC_DOS_PROFILE_DOS16_CP850    3
#define MAC_DOS_PROFILE_WIN16_CP437    4
#define MAC_DOS_PROFILE_OS2_16_CP850   5
#define MAC_DOS_PROFILE_OS2_FAT_CP850  6
#define MAC_DOS_PROFILE_CP850_LFN      7

static int mac_dos_profile_codepage(int profile)
{
    if (profile == MAC_DOS_PROFILE_CP437_83 ||
        profile == MAC_DOS_PROFILE_WIN16_CP437)
        return BP_CP_437;
    return profile == MAC_DOS_PROFILE_NONE ? BP_CP_INVALID : BP_CP_850;
}

static bp_uint8 mac_dos_profile_platform(int profile)
{
    if (profile == MAC_DOS_PROFILE_WIN16_CP437) return BP_OS_WIN16;
    if (profile == MAC_DOS_PROFILE_OS2_16_CP850 ||
        profile == MAC_DOS_PROFILE_OS2_FAT_CP850) return BP_OS_OS2;
    return BP_OS_DOS;
}

static const char *mac_dos_profile_name(int profile)
{
    switch (profile) {
    case MAC_DOS_PROFILE_CP850_83: return "DOS CP850 8.3";
    case MAC_DOS_PROFILE_CP437_83: return "DOS CP437 8.3";
    case MAC_DOS_PROFILE_DOS16_CP850: return "DOS16 CP850 mini";
    case MAC_DOS_PROFILE_WIN16_CP437: return "Win16 CP437 mini";
    case MAC_DOS_PROFILE_OS2_16_CP850: return "OS/2-16 CP850 mini";
    case MAC_DOS_PROFILE_OS2_FAT_CP850: return "OS/2 FAT CP850";
    case MAC_DOS_PROFILE_CP850_LFN: return "DOS CP850 LFN";
    default: return "DOS-family 8.3";
    }
}

static int mac_dos_lfn_component_valid(const char *component, size_t length)
{
    size_t stem = 0, i;
    char reserved[9];
    if (length == 0 || length > 255U || component[length - 1U] == '.' ||
        component[length - 1U] == ' ') return 0;
    for (i = 0; i < length; i++) {
        unsigned char c = (unsigned char)component[i];
        if (c < 0x20U || c == 0x7FU || c == '\\' ||
            strchr("\"*:<>?|", c) != NULL ||
            (c == ' ' && (i + 1U == length || component[i + 1U] == '.')))
            return 0;
    }
    while (stem < length && component[stem] != '.') stem++;
    if (stem <= 8U) {
        for (i = 0; i < stem; i++) {
            unsigned char c = (unsigned char)component[i];
            reserved[i] = (char)(c >= 'a' && c <= 'z'
                               ? c - 'a' + 'A' : c);
        }
        reserved[stem] = '\0';
        if (strcmp(reserved, "CON") == 0 || strcmp(reserved, "PRN") == 0 ||
            strcmp(reserved, "AUX") == 0 || strcmp(reserved, "NUL") == 0 ||
            (stem == 4U && reserved[3] >= '1' && reserved[3] <= '9' &&
             (memcmp(reserved, "COM", 3) == 0 ||
              memcmp(reserved, "LPT", 3) == 0))) return 0;
    }
    return 1;
}

static int mac_dos_lfn_profile_preflight(const bp_archive_t *archive)
{
    bp_uint32 i;
    int rc;
    rc = mac_legacy_name_profile_preflight(
        archive, BP_CP_850, 255U, 259U, "DOS CP850 LFN", 0, 1, 0,
        BP_OS_DOS);
    if (rc != BP_OK) return rc;
    for (i = 0; i < archive->entries_written; i++) {
        const bp_entry_t *entry = &archive->entry_list[i];
        char local[4096];
        size_t length, start, j;
        if (entry->entry_type != BP_TYPE_DATA &&
            entry->entry_type != BP_TYPE_DIR) continue;
        if (bp_utf8_to_local(entry->name, local, (int)sizeof(local),
                             BP_CP_850) != 0) return BP_ERR_INVALID_ARG;
        length = strlen(local);
        if (entry->entry_type == BP_TYPE_DIR && length != 0 &&
            local[length - 1U] == '/') local[--length] = '\0';
        for (start = 0, j = 0; j <= length; j++) {
            if (j == length || local[j] == '/') {
                if (!mac_dos_lfn_component_valid(local + start, j - start)) {
                    fprintf(stderr,
                            "boltpack: DOS CP850 LFN component is illegal or too long: %s\n",
                            entry->name);
                    return BP_ERR_INVALID_ARG;
                }
                start = j + 1U;
            }
        }
    }
    return BP_OK;
}

static int mac_dos_profile_preflight(const bp_archive_t *archive, int profile)
{
    if (profile == MAC_DOS_PROFILE_CP850_LFN)
        return mac_dos_lfn_profile_preflight(archive);
    return mac_legacy_name_profile_preflight(
        archive, mac_dos_profile_codepage(profile), 12U, 259U,
        mac_dos_profile_name(profile), 0, 1, 1,
        mac_dos_profile_platform(profile));
}

static int mac_cpm86_profile_preflight(const bp_archive_t *archive)
{
    char names[256][BP_CPM86_NAME_SIZE];
    bp_uint32 i, j;
    if (archive->entries_written > 256U) return BP_ERR_OVERFLOW;
    if (archive->block_size > BP_BLOCK_32K ||
        (archive->method != BP_METHOD_STORED &&
         archive->method != BP_METHOD_BOLTLITE))
        return BP_ERR_UNSUPPORTED_METHOD;
    for (i = 0; i < archive->entries_written; i++) {
        const bp_entry_t *entry = &archive->entry_list[i];
        if (entry->entry_type != BP_TYPE_DATA || entry->flags != 0 ||
            !bp_u64_is_zero(entry->mtime) ||
            (entry->method != BP_METHOD_STORED &&
             entry->method != BP_METHOD_BOLTLITE) ||
            entry->block_size > BP_BLOCK_32K ||
            (entry->block_size == 0 &&
             entry->original_size.lo > BP_BLOCK_32K) ||
            entry->original_size.hi != 0 ||
            entry->original_size.lo > 0x7FFFFFFFUL ||
            strchr(entry->name, '/') != NULL ||
            strchr(entry->name, '\\') != NULL ||
            strchr(entry->name, ':') != NULL ||
            !bp_cpm86_project_name(entry->name, names[i]) ||
            strcmp(entry->name, names[i]) != 0) {
            fprintf(stderr, "boltpack: archive entry violates CP/M-86 profile: %s\n",
                    entry->name);
            return BP_ERR_PARTIAL;
        }
        for (j = 0; j < i; j++) {
            if (strcmp(names[i], names[j]) == 0) {
                fprintf(stderr, "boltpack: CP/M-86 projected name collision: %s\n",
                        entry->name);
                return BP_ERR_INVALID_ARG;
            }
        }
    }
    return BP_OK;
}

static int dos_target_codepage(target_profile_t profile)
{
    switch (profile) {
    case TARGET_PROFILE_DOS_CP850_83:
    case TARGET_PROFILE_DOS_CP850_LFN:
    case TARGET_PROFILE_DOS16_CP850_MINI:
    case TARGET_PROFILE_OS2_16_CP850_MINI:
    case TARGET_PROFILE_OS2_FAT_CP850: return BP_CP_850;
    case TARGET_PROFILE_DOS_CP437_83:
    case TARGET_PROFILE_WIN16_CP437_MINI: return BP_CP_437;
    default: return BP_CP_INVALID;
    }
}

static int dos_target_component_83(const char *component, size_t length)
{
    return mac_dos_component_83(component, length);
}

static int dos_lfn_component_valid(const char *component, size_t length)
{
    return mac_dos_lfn_component_valid(component, length);
}

#include "../common/target_auto.h"
#include "../common/x68000_target_name.h"
#include "../common/target_utf8_preflight.h"

/* Run the shared UTF-8 target checks. Create validates the collected jobs
 * before the archive table is finalized; append also validates the existing
 * staged archive so the resulting archive stays inside the profile. */
static int mac_utf8_target_preflight(const add_job_list_t *jobs,
                                     bp_archive_t *existing,
                                     bp_uint8 method, bp_uint32 block_size)
{
    if (g_mac_utf8_profile == TARGET_PROFILE_NONE) return BP_OK;
    if (g_mac_utf8_profile == TARGET_PROFILE_PLAN9_UTF8)
        return plan9_target_preflight(jobs, existing, method, block_size);
    if (g_mac_utf8_profile == TARGET_PROFILE_HAIKU_BFS)
        return haiku_target_preflight(jobs, existing, method);
    return linux_target_preflight(jobs, existing,
               g_mac_utf8_profile == TARGET_PROFILE_LINUX_MINI,
               method, block_size);
}

static int mac_x68000_profile_preflight(const bp_archive_t *archive)
{
    x68k_path_index_t paths;
    bp_uint32 i;
    int rc = x68k_path_index_init(&paths);
    if (rc != BP_OK) return rc;
    for (i = 0; i < archive->entries_written; i++) {
        const bp_entry_t *entry = &archive->entry_list[i];
        if (entry->entry_type != BP_TYPE_DATA && entry->entry_type != BP_TYPE_DIR) {
            rc = BP_ERR_PARTIAL;
            break;
        }
        if (entry->entry_type == BP_TYPE_DATA &&
            (entry->original_size.hi != 0 || entry->original_size.lo > 0x7FFFFFFFUL)) {
            rc = BP_ERR_OVERFLOW;
            break;
        }
        rc = x68000_target_add_name(&paths, entry->name,
                                     entry->entry_type == BP_TYPE_DIR);
        if (rc != BP_OK) break;
    }
    x68k_path_index_free(&paths);
    return rc;
}

static int mac_cpm86_archive_size_check(FILE *fp)
{
    off_t end, current;
    if (fflush(fp) != 0) return BP_ERR_IO;
    current = ftello(fp);
    if (current < 0 || fseeko(fp, 0, SEEK_END) != 0) return BP_ERR_IO;
    end = ftello(fp);
    if (end < 0) return BP_ERR_IO;
    if (fseeko(fp, current, SEEK_SET) != 0) return BP_ERR_IO;
    return end <= (off_t)0x7FFFFFFFL ? BP_OK : BP_ERR_OVERFLOW;
}

/* Resolve the user-selected extraction root one directory at a time. Once
 * this succeeds, archive-controlled paths are resolved only below this fd. */
static int extract_open_root(const char *path)
{
    char copy[4096];
    char *p, *component;
    int fd, next;
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof(copy)) { errno = EINVAL; return -1; }
    memcpy(copy, path, n + 1);
    fd = open(path[0] == '/' ? "/" : ".",
              O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return -1;
    p = copy;
    while (*p != '\0') {
        while (*p == '/') p++;
        if (*p == '\0') break;
        component = p;
        while (*p != '\0' && *p != '/') p++;
        if (*p != '\0') *p++ = '\0';
        if (strcmp(component, ".") == 0) continue;
        next = openat(fd, component,
                      O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (next < 0 && errno == ENOENT) {
            if (mkdirat(fd, component, 0755) != 0 && errno != EEXIST) {
                close(fd);
                return -1;
            }
            next = openat(fd, component,
                          O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        }
        if (next < 0) { close(fd); return -1; }
        close(fd);
        fd = next;
    }
    return fd;
}

static int extract_restore_fd_mtime(int fd, bp_uint64 value)
{
    struct timespec times[2];
    int rc;
    rc = bp_mtime_to_time_t(value, &times[1].tv_sec);
    if (rc != BP_OK) return rc;
    times[0].tv_sec = 0;
    times[0].tv_nsec = UTIME_OMIT;
    times[1].tv_nsec = 0;
    return futimens(fd, times) == 0 ? BP_OK : BP_ERR_IO;
}

static int extract_restore_link_mtime_at(int parent_fd, const char *name,
                                         bp_uint64 value)
{
    struct timespec times[2];
    int rc = bp_mtime_to_time_t(value, &times[1].tv_sec);
    if (rc != BP_OK) return rc;
    times[0].tv_sec = 0;
    times[0].tv_nsec = UTIME_OMIT;
    times[1].tv_nsec = 0;
    return utimensat(parent_fd, name, times, AT_SYMLINK_NOFOLLOW) == 0
         ? BP_OK : BP_ERR_IO;
}

static int extract_fd_matches_identity(int fd, dev_t device, ino_t inode)
{
    struct stat st;
    return fd >= 0 && fstat(fd, &st) == 0 &&
           st.st_dev == device && st.st_ino == inode;
}

static int extract_make_stage_at(mac_extract_output_t *output)
{
    static unsigned long counter;
    int fd, tries;
    for (tries = 0; tries < 256; tries++) {
        sprintf(output->temporary, ".boltpack-%08lx-%08lx",
                (unsigned long)getpid(), ++counter);
        fd = openat(output->parent_fd, output->temporary,
                    O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0 || errno != EEXIST) return fd;
    }
    errno = EEXIST;
    return -1;
}

static int extract_publish_symlink(mac_extract_output_t *output,
                                   const char *target, int force,
                                   const bp_entry_t *entry,
                                   extract_ctx_t *ctx)
{
    static unsigned long counter;
    struct stat staged_stat;
    int rc = BP_OK, staged = 0, tries;
    for (tries = 0; tries < 256; tries++) {
        sprintf(output->temporary, ".boltpack-link-%08lx-%08lx",
                (unsigned long)getpid(), ++counter);
        if (symlinkat(target, output->parent_fd, output->temporary) == 0) {
            staged = 1;
            break;
        }
        if (errno != EEXIST) return BP_ERR_IO;
    }
    if (!staged) return BP_ERR_IO;
    if (fstatat(output->parent_fd, output->temporary, &staged_stat,
                AT_SYMLINK_NOFOLLOW) != 0) {
        unlinkat(output->parent_fd, output->temporary, 0);
        return BP_ERR_IO;
    }
    if (entry->flags & BP_ENTRY_FLAG_MTIME_VALID) {
        int time_rc = extract_restore_link_mtime_at(output->parent_fd,
                                                    output->temporary,
                                                    entry->mtime);
        if (time_rc == BP_ERR_OVERFLOW) {
            ctx->partial_count++;
            rc = BP_ERR_PARTIAL;
        } else if (time_rc != BP_OK) {
            rc = time_rc;
        }
    }
    if (rc == BP_OK || rc == BP_ERR_PARTIAL) {
        if (force) {
            if (renameat(output->parent_fd, output->temporary,
                         output->parent_fd, output->destination) != 0)
                rc = BP_ERR_IO;
            else {
                staged = 0;
                ctx->subject_device = staged_stat.st_dev;
                ctx->subject_inode = staged_stat.st_ino;
                ctx->subject_identity_valid = 1;
            }
        } else if (extract_commit_noreplace(output->parent_fd,
                                            output->temporary,
                                            output->destination) != 0) {
            rc = BP_ERR_IO;
        } else {
            staged = 0;
            ctx->subject_device = staged_stat.st_dev;
            ctx->subject_inode = staged_stat.st_ino;
            ctx->subject_identity_valid = 1;
        }
    }
    if (staged) (void)unlinkat(output->parent_fd, output->temporary, 0);
    return rc;
}

static int extract_queue_directory(extract_ctx_t *ctx, const char *name,
                                   const bp_entry_t *entry, int fd)
{
    mac_dir_restore_t *d;
    struct stat st;
    if (ctx->directory_count >= MACOS_DIR_QUEUE_MAX) {
        ctx->partial_count++;
        return BP_ERR_PARTIAL;
    }
    d = &ctx->directories[ctx->directory_count];
    d->path = (char *)malloc(strlen(name) + 1);
    if (d->path == NULL) return BP_ERR_NOMEM;
    strcpy(d->path, name);
    d->mtime = entry->mtime;
    d->mtime_valid = (entry->flags & BP_ENTRY_FLAG_MTIME_VALID) != 0;
    if (fstat(fd, &st) != 0) { free(d->path); d->path = NULL; return BP_ERR_IO; }
    d->device = st.st_dev;
    d->inode = st.st_ino;
    d->identity_valid = 1;
    ctx->directory_count++;
    return BP_OK;
}

static mac_dir_restore_t *extract_find_directory(extract_ctx_t *ctx,
                                                  const char *path)
{
    bp_uint32 i;
    for (i = 0; i < ctx->directory_count; i++)
        if (strcmp(ctx->directories[i].path, path) == 0)
            return &ctx->directories[i];
    return NULL;
}

static void extract_finish_directories(extract_ctx_t *ctx)
{
    bp_uint32 done;
    for (done = 0; done < ctx->directory_count; done++) {
        bp_uint32 i, best = done;
        size_t best_len = strlen(ctx->directories[best].path);
        for (i = done + 1; i < ctx->directory_count; i++) {
            size_t len = strlen(ctx->directories[i].path);
            if (len > best_len) { best = i; best_len = len; }
        }
        if (best != done) {
            mac_dir_restore_t swap = ctx->directories[done];
            ctx->directories[done] = ctx->directories[best];
            ctx->directories[best] = swap;
        }
        {
            int fd = extract_open_directory(ctx->root_fd,
                                            ctx->directories[done].path, 0);
            if (fd < 0) {
                ctx->partial_count++;
                continue;
            }
            if (!ctx->directories[done].identity_valid ||
                !extract_fd_matches_identity(fd,
                                             ctx->directories[done].device,
                                             ctx->directories[done].inode)) {
                ctx->partial_count++;
                close(fd);
                continue;
            }
            if (ctx->directories[done].mode_valid &&
                fchmod(fd, (mode_t)(ctx->directories[done].mode & 0777)) != 0)
                ctx->partial_count++;
            if (ctx->directories[done].mtime_valid &&
                extract_restore_fd_mtime(fd,
                                         ctx->directories[done].mtime) != BP_OK)
                ctx->partial_count++;
            close(fd);
        }
    }
}

static void extract_finish_file_mode(extract_ctx_t *ctx)
{
    if (ctx->pending_file_mode_valid) {
        if (ctx->subject_fd < 0 || !ctx->subject_identity_valid ||
            !extract_fd_matches_identity(ctx->subject_fd,
                                         ctx->subject_device,
                                         ctx->subject_inode) ||
            fchmod(ctx->subject_fd,
                   (mode_t)(ctx->pending_file_mode & 0777)) != 0)
            ctx->partial_count++;
        ctx->pending_file_mode_valid = 0;
    }
    if (ctx->subject_fd >= 0) {
        close(ctx->subject_fd);
        ctx->subject_fd = -1;
    }
}

static void extract_ctx_destroy(extract_ctx_t *ctx)
{
    bp_uint32 i;
    if (ctx->directories != NULL) {
        for (i = 0; i < ctx->directory_count; i++)
            free(ctx->directories[i].path);
        free(ctx->directories);
        ctx->directories = NULL;
    }
    if (ctx->root_fd >= 0) {
        close(ctx->root_fd);
        ctx->root_fd = -1;
    }
    if (ctx->subject_fd >= 0) {
        close(ctx->subject_fd);
        ctx->subject_fd = -1;
    }
}

/* Strip leading '/' from an entry name (tar-style), warning once. */
static const char *extract_entry_name(const bp_entry_t *entry,
                                      extract_ctx_t *ctx)
{
    const char *name = entry->name;

    while (*name == '/') name++;
    if (name != entry->name && !ctx->slash_warned) {
        fprintf(stderr,
                "boltpack: removing leading '/' from member names\n");
        ctx->slash_warned = 1;
    }
    return name;
}

static bp_io_t *extract_open(const bp_entry_t *entry, void *user_data)
{
    extract_ctx_t *ctx = (extract_ctx_t *)user_data;
    FILE *fp;
    mac_extract_output_t *output;
    meta_extract_t *mex;
    rsrc_extract_t *rex;
    const char *name;

    /* A hostile archive must not choose where we write: refuse ".."
     * components, backslashes, and drive letters outright. */
    name = extract_entry_name(entry, ctx);
    if (!bp_name_is_safe(name)) {
        fprintf(stderr, "boltpack: skipping entry with unsafe name: %s\n",
                entry->name);
        ctx->unsafe_count++;
        ctx->partial_count++;
        return NULL;
    }

    if (entry->entry_type == BP_TYPE_DATA ||
        entry->entry_type == BP_TYPE_DIR ||
        entry->entry_type == BP_TYPE_SYMLINK) {
        size_t n = strlen(name);
        extract_finish_file_mode(ctx);
        if (n >= sizeof(ctx->subject_name)) {
            ctx->open_error = BP_ERR_NAME_TOO_LONG;
            return NULL;
        }
        memcpy(ctx->subject_name, name, n + 1);
        ctx->subject_type = entry->entry_type;
        ctx->subject_succeeded = 0;
        ctx->subject_identity_valid = 0;
    }

    /* --- Directory ---------------------------------------------------- */
    if (entry->entry_type == BP_TYPE_DIR) {
        ctx->dir_count++;
        if (g_verbosity == VERB_DEFAULT)
            printf("   creating: %s\n", entry->name);
        if (!ctx->dry_run) {
            int fd = extract_open_directory(ctx->root_fd, name, 1);
            int r;
            if (fd < 0) {
                ctx->open_error = BP_ERR_IO;
                return NULL;
            }
            r = extract_queue_directory(ctx, name, entry, fd);
            if (r == BP_ERR_NOMEM || r == BP_ERR_IO) ctx->open_error = r;
            else if (r == BP_OK) {
                mac_dir_restore_t *d = extract_find_directory(ctx, name);
                ctx->subject_succeeded = 1;
                if (d != NULL && d->identity_valid) {
                    ctx->subject_device = d->device;
                    ctx->subject_inode = d->inode;
                    ctx->subject_identity_valid = 1;
                }
            }
            close(fd);
        }
        return NULL;
    }

    /* --- Native attribute container (extended attributes) ------------- */
    if (entry->entry_type == BP_TYPE_META &&
        entry->platform == BP_META_NATIVE_ATTRS) {
        bp_uint32 payload_size;

        if (ctx->dry_run) return bp_archive_dry_run_stream();
        if (entry->original_size.hi != 0 ||
            entry->original_size.lo < BP_NATTR_HEADER_SIZE ||
            entry->original_size.lo > BP_NATTR_MAX_PAYLOAD) {
            fprintf(stderr,
                    "boltpack: skipping attributes of %s: container size %lu "
                    "is outside %lu..%lu bytes\n", entry->name,
                    (unsigned long)entry->original_size.lo,
                    BP_NATTR_HEADER_SIZE, BP_NATTR_MAX_PAYLOAD);
            ctx->partial_count++;
            return NULL;
        }
        payload_size = entry->original_size.lo;
        rex = (rsrc_extract_t *)malloc(sizeof(rsrc_extract_t));
        if (!rex) { ctx->open_error = BP_ERR_NOMEM; return NULL; }
        rex->buf = (unsigned char *)malloc(payload_size);
        if (!rex->buf) { free(rex); ctx->open_error = BP_ERR_NOMEM; return NULL; }
        rex->cap = payload_size;
        rex->len = 0;
        rex->pos = 0;
        rex->io.read   = rsrc_read_fn;
        rex->io.write  = rsrc_write_fn;
        rex->io.seek   = rsrc_seek_fn;
        rex->io.tell   = rsrc_tell_fn;
        rex->io.handle = rex;
        return &rex->io;
    }

    /* --- Metadata ----------------------------------------------------- */
    if (entry->entry_type == BP_TYPE_META) {
        if (entry->platform != BP_OS_MACOSX &&
            entry->platform != BP_OS_MACOS9) {
            if (!ctx->dry_run) ctx->partial_count++;
            return NULL;
        }

        if (entry->original_size.hi != 0 || entry->original_size.lo == 0 ||
            entry->original_size.lo > META_EXTRACT_BUF) {
            if (!ctx->dry_run) ctx->partial_count++;
            return NULL;
        }
        if (ctx->dry_run) return bp_archive_dry_run_stream();

        mex = (meta_extract_t *)malloc(sizeof(meta_extract_t));
        if (!mex) { ctx->open_error = BP_ERR_NOMEM; return NULL; }

        mex->wctx.buf = mex->buf;
        mex->wctx.cap = sizeof(mex->buf);
        mex->wctx.len = 0;
        mex->wctx.pos = 0;

        mex->io.read   = wbuf_read_fn;
        mex->io.write  = wbuf_write_fn;
        mex->io.seek   = wbuf_seek_fn;
        mex->io.tell   = wbuf_tell_fn;
        mex->io.handle = &mex->wctx;
        return &mex->io;
    }

    /* --- Resource fork ------------------------------------------------ */
    if (entry->entry_type == BP_TYPE_RSRC) {
        bp_uint32 rsrc_sz;

        if (ctx->dry_run) return bp_archive_dry_run_stream();

        if (entry->original_size.hi != 0 || entry->original_size.lo == 0 ||
            entry->original_size.lo > MACOS_RSRC_MAX) {
            ctx->partial_count++;
            return NULL;
        }
        rsrc_sz = entry->original_size.lo;

        rex = (rsrc_extract_t *)malloc(sizeof(rsrc_extract_t));
        if (!rex) { ctx->open_error = BP_ERR_NOMEM; return NULL; }

        rex->buf = (unsigned char *)malloc(rsrc_sz);
        if (!rex->buf) { free(rex); ctx->open_error = BP_ERR_NOMEM; return NULL; }
        rex->cap = rsrc_sz;
        rex->len = 0;
        rex->pos = 0;

        rex->io.read   = rsrc_read_fn;
        rex->io.write  = rsrc_write_fn;
        rex->io.seek   = rsrc_seek_fn;
        rex->io.tell   = rsrc_tell_fn;
        rex->io.handle = rex;
        return &rex->io;
    }

    /* --- Symlink ------------------------------------------------------- */
    if (entry->entry_type == BP_TYPE_SYMLINK) {
        char leaf[4096];
        int parent_fd;
        ctx->file_count++;
        if (g_verbosity == VERB_DEFAULT)
            printf("    linking: %s\n", entry->name);
        if (ctx->dry_run) return bp_archive_dry_run_stream();
        parent_fd = extract_open_parent(ctx->root_fd, name, leaf, sizeof(leaf));
        if (parent_fd < 0) { ctx->open_error = BP_ERR_IO; return NULL; }
        if (!ctx->force) {
            struct stat st_buf;
            if (fstatat(parent_fd, leaf, &st_buf, AT_SYMLINK_NOFOLLOW) == 0) {
                close(parent_fd);
                ctx->partial_count++;
                return NULL;
            }
            if (errno != ENOENT) {
                close(parent_fd);
                ctx->open_error = BP_ERR_IO;
                return NULL;
            }
        }
        fp = tmpfile();
        if (fp == NULL) {
            close(parent_fd);
            ctx->open_error = BP_ERR_IO;
            return NULL;
        }
        output = (mac_extract_output_t *)calloc(1, sizeof(*output));
        if (output == NULL) {
            fclose(fp); close(parent_fd); ctx->open_error = BP_ERR_NOMEM;
            return NULL;
        }
        output->parent_fd = parent_fd;
        strcpy(output->destination, leaf);
        bp_io_from_file(&output->io, fp);
        return &output->io;
    }

    /* --- Regular file ------------------------------------------------- */
    ctx->file_count++;
    if (g_verbosity == VERB_DEFAULT)
        printf(" extracting: %s\n", entry->name);
    if (ctx->dry_run) return bp_archive_dry_run_stream();
    {
        char leaf[4096];
        int parent_fd = extract_open_parent(ctx->root_fd, name,
                                            leaf, sizeof(leaf));
        int fd;
        if (parent_fd < 0) { ctx->open_error = BP_ERR_IO; return NULL; }
        if (!ctx->force) {
            struct stat st_buf;
            if (fstatat(parent_fd, leaf, &st_buf, AT_SYMLINK_NOFOLLOW) == 0) {
                fprintf(stderr,
                        "boltpack: file exists (use -f to overwrite): %s\n",
                        entry->name);
                close(parent_fd);
                ctx->partial_count++;
                return NULL;
            } else if (errno != ENOENT) {
                close(parent_fd);
                ctx->open_error = BP_ERR_IO;
                return NULL;
            }
        }
        output = (mac_extract_output_t *)calloc(1, sizeof(*output));
        if (output == NULL) {
            close(parent_fd); ctx->open_error = BP_ERR_NOMEM; return NULL;
        }
        output->parent_fd = parent_fd;
        strcpy(output->destination, leaf);
        fd = extract_make_stage_at(output);
        if (fd < 0) {
            close(parent_fd); free(output); ctx->open_error = BP_ERR_IO;
            return NULL;
        }
        fp = fdopen(fd, "wb");
        if (fp == NULL) {
            close(fd);
            unlinkat(parent_fd, output->temporary, 0);
            close(parent_fd); free(output); ctx->open_error = BP_ERR_IO;
            return NULL;
        }
    }
    output->staged = 1;
    bp_io_from_file(&output->io, fp);
    return &output->io;
}

/* ---- native attribute container: extract side ------------------------- */

#ifdef __APPLE__
/* Reach the extracted subject for fsetxattr.  A file uses the staged
 * descriptor the extractor still holds; a directory is reopened no-follow
 * through its parent.  Both are checked against the identity recorded when
 * the subject was created.  Returns a descriptor, or -1 with *why set.
 * *own_fd and *parent_fd tell the caller what to close afterwards. */
static int nattr_subject_fd(extract_ctx_t *ctx, const char *name,
                            int *own_fd, int *parent_fd, const char **why)
{
    char leaf[4096];
    char bare[4096];
    size_t bare_len;
    int fd = -1;

    *own_fd = 0;
    *parent_fd = -1;
    *why = NULL;
    if (ctx->subject_type == BP_TYPE_DATA) {
        fd = ctx->subject_fd;
        if (fd < 0) { *why = "the extracted file is no longer open"; return -1; }
        if (!ctx->subject_identity_valid ||
            !extract_fd_matches_identity(fd, ctx->subject_device,
                                         ctx->subject_inode)) {
            *why = "the extracted file changed identity";
            return -1;
        }
        return fd;
    }
    if (ctx->subject_type == BP_TYPE_DIR) {
        mac_dir_restore_t *d = extract_find_directory(ctx, name);
        /* Directory names end in '/'; the parent lookup wants the bare path. */
        bare_len = strlen(name);
        if (bare_len >= sizeof(bare)) { *why = "the path is too long"; return -1; }
        memcpy(bare, name, bare_len + 1);
        while (bare_len > 0 && bare[bare_len - 1] == '/') bare[--bare_len] = '\0';
        *parent_fd = bare_len == 0 ? -1 :
                     extract_open_parent(ctx->root_fd, bare, leaf,
                                         sizeof(leaf));
        if (*parent_fd < 0) { *why = "cannot open the parent directory"; return -1; }
        fd = openat(*parent_fd, leaf, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) {
            *why = "cannot reopen the directory";
            close(*parent_fd); *parent_fd = -1;
            return -1;
        }
        if (d == NULL || !d->identity_valid ||
            !extract_fd_matches_identity(fd, d->device, d->inode)) {
            *why = "the directory changed identity";
            close(fd); close(*parent_fd); *parent_fd = -1;
            return -1;
        }
        *own_fd = 1;
        return fd;
    }
    *why = "the subject is not a file or directory";
    return -1;
}
#endif /* __APPLE__ */

/* Apply a BPNA container to the subject that was just extracted.  Every
 * refusal and failure is reported with the item name and the reason so that
 * a problem can be traced from the message alone.  Returns BP_OK when every
 * attribute was applied, BP_ERR_PARTIAL otherwise (never a fatal error: the
 * file data is already safely written). */
static int nattr_apply(extract_ctx_t *ctx, const bp_entry_t *entry,
                       const char *name, const unsigned char *data,
                       unsigned long size)
{
    bp_nattr_info_t info;
    bp_nattr_iter_t it;
    const char *aname;
    const unsigned char *avalue;
    unsigned long aname_len, avalue_len;
    int parse_rc, rc = BP_OK;
#ifdef __APPLE__
    int fd, own_fd, parent_fd;
    const char *why;
#endif

    if (!ctx->subject_succeeded || strcmp(name, ctx->subject_name) != 0) {
        fprintf(stderr,
                "boltpack: attributes for %s not applied: the item itself was "
                "not extracted\n", entry->name);
        return BP_ERR_PARTIAL;
    }
    parse_rc = bp_nattr_parse(data, size, &info);
    if (parse_rc == BP_NATTR_UNSUPPORTED) {
        fprintf(stderr,
                "boltpack: attributes for %s not applied: container version "
                "%u is newer than this boltpack understands\n",
                entry->name, (unsigned)info.version);
        return BP_ERR_PARTIAL;
    }
    if (parse_rc != BP_NATTR_OK) {
        fprintf(stderr,
                "boltpack: attributes for %s not applied: malformed container "
                "(%lu bytes)\n", entry->name, size);
        return BP_ERR_PARTIAL;
    }
    if (info.origin != BP_OS_MACOSX) {
        fprintf(stderr,
                "boltpack: attributes for %s not applied: they come from "
                "platform 0x%02X, not macOS\n", entry->name,
                (unsigned)info.origin);
        return BP_ERR_PARTIAL;
    }
    if ((info.subject_type == 0 && ctx->subject_type != BP_TYPE_DATA) ||
        (info.subject_type == 4 && ctx->subject_type != BP_TYPE_DIR)) {
        fprintf(stderr,
                "boltpack: attributes for %s not applied: container is for a "
                "%s but the item is a %s\n", entry->name,
                info.subject_type == 0 ? "file" : "directory",
                ctx->subject_type == BP_TYPE_DATA ? "file" : "directory");
        return BP_ERR_PARTIAL;
    }

#ifdef __APPLE__
    fd = nattr_subject_fd(ctx, name, &own_fd, &parent_fd, &why);
    if (fd < 0) {
        fprintf(stderr, "boltpack: attributes for %s not applied: %s\n",
                entry->name, why);
        g_nattr_items_failed += info.count;
        return BP_ERR_PARTIAL;
    }
    bp_nattr_iter_begin(&info, &it);
    while (bp_nattr_iter_next(&it, &aname, &aname_len, &avalue, &avalue_len)) {
        char attr[BP_NATTR_MAX_NAME + 1];
        memcpy(attr, aname, (size_t)aname_len);
        attr[aname_len] = '\0';
        if (nattr_reserved_name(attr) != 0) {
            fprintf(stderr,
                    "boltpack: attribute '%s' of %s not applied: the name is "
                    "reserved or system managed\n", attr, entry->name);
            g_nattr_items_failed++;
            rc = BP_ERR_PARTIAL;
            continue;
        }
        if (fsetxattr(fd, attr, avalue, (size_t)avalue_len, 0, 0) != 0) {
            fprintf(stderr,
                    "boltpack: cannot set attribute '%s' (%lu bytes) on %s: "
                    "%s (errno %d)\n", attr, avalue_len, entry->name,
                    strerror(errno), errno);
            g_nattr_items_failed++;
            rc = BP_ERR_PARTIAL;
            continue;
        }
        g_nattr_items_restored++;
        nattr_trace("%s: restored '%s' (%lu bytes)", entry->name, attr,
                    avalue_len);
    }
    if (own_fd) close(fd);
    if (parent_fd >= 0) close(parent_fd);
#else
    (void)it; (void)aname; (void)avalue; (void)aname_len; (void)avalue_len;
    fprintf(stderr,
            "boltpack: attributes for %s (%u item%s) not applied: extended "
            "attributes can only be restored by the macOS build\n",
            entry->name, info.count, info.count == 1 ? "" : "s");
    g_nattr_items_failed += info.count;
    rc = BP_ERR_PARTIAL;
#endif /* __APPLE__ */
    return rc;
}

/* End-of-run summary for extraction. */
static void nattr_report_extract(void)
{
    if (g_nattr_items_restored > 0 && g_verbosity == VERB_DEFAULT)
        printf("native attributes: %lu restored\n", g_nattr_items_restored);
    if (g_nattr_items_failed > 0)
        fprintf(stderr,
                "boltpack: warning: %lu native attribute%s could not be "
                "restored (see the messages above)\n", g_nattr_items_failed,
                g_nattr_items_failed == 1 ? "" : "s");
    if (g_classic_date_partial > 0)
        fprintf(stderr,
                "boltpack: note: %lu item%s counted as partial only because "
                "the Classic creation date is not restored\n",
                g_classic_date_partial, g_classic_date_partial == 1 ? "" : "s");
}

static int extract_done(const bp_entry_t *entry, bp_io_t *out, int status,
                        void *user_data)
{
    extract_ctx_t *ctx = (extract_ctx_t *)user_data;
    const char *name = extract_entry_name(entry, ctx);
    int rc = BP_OK;

    if (status != BP_OK) {
        if (entry->entry_type == BP_TYPE_META &&
            entry->platform == BP_META_NATIVE_ATTRS) {
            rsrc_extract_t *rex = (rsrc_extract_t *)out;
            free(rex->buf);
            free(rex);
        } else if (entry->entry_type == BP_TYPE_META) free((meta_extract_t *)out);
        else if (entry->entry_type == BP_TYPE_RSRC) {
            rsrc_extract_t *rex = (rsrc_extract_t *)out;
            free(rex->buf);
            free(rex);
        } else {
            mac_extract_output_t *output = (mac_extract_output_t *)out;
            fclose((FILE *)out->handle);
            if (output->staged)
                unlinkat(output->parent_fd, output->temporary, 0);
            if (output->parent_fd >= 0) close(output->parent_fd);
            free(output);
        }
        ctx->subject_succeeded = 0;
        return BP_OK;
    }

    /* --- Native attribute container ----------------------------------- */
    if (entry->entry_type == BP_TYPE_META &&
        entry->platform == BP_META_NATIVE_ATTRS) {
        rsrc_extract_t *nex = (rsrc_extract_t *)out;
        rc = nattr_apply(ctx, entry, name, nex->buf, (unsigned long)nex->len);
        free(nex->buf);
        free(nex);
        if (rc == BP_ERR_PARTIAL) ctx->partial_count++;
        return rc;
    }

    /* --- macOS / Classic Mac metadata --------------------------------- */
    if (entry->entry_type == BP_TYPE_META) {
        meta_extract_t *mex = (meta_extract_t *)out;

        if (!ctx->subject_succeeded || strcmp(name, ctx->subject_name) != 0) {
            ctx->partial_count++;
            free(mex);
            return BP_ERR_PARTIAL;
        }
        if (entry->platform == BP_OS_MACOSX) {
            bp_uint16 mode;
            if (mex->wctx.len != MACOS_MODE_META_SIZE) rc = BP_ERR_CORRUPT;
            else {
                mode = macos_decode_mode_meta(mex->wctx.buf,
                                              (int)mex->wctx.len);
                if (ctx->subject_type == BP_TYPE_DIR) {
                    mac_dir_restore_t *d = extract_find_directory(ctx, name);
                    if (d == NULL) rc = BP_ERR_PARTIAL;
                    else { d->mode = mode; d->mode_valid = 1; }
                } else if (ctx->subject_type == BP_TYPE_DATA) {
                    strcpy(ctx->pending_file_path, name);
                    ctx->pending_file_mode = mode;
                    ctx->pending_file_mode_valid = 1;
                } else {
                    rc = BP_ERR_PARTIAL;
                }
            }
        } else if (entry->platform == BP_OS_MACOS9) {
            /* Classic Mac meta (10 or 18 bytes) -> Finder info xattr. */
#ifdef __APPLE__
            unsigned char fi_out[APPLE_FINDERINFO_SIZE];
            int parent_fd = -1, fd, own_fd = 0;
            const char *why = NULL;
            int identity_ok;
            fd = nattr_subject_fd(ctx, name, &own_fd, &parent_fd, &why);
            identity_ok = fd >= 0;
            if (macos_decode_classic_meta(mex->wctx.buf,
                                          (int)mex->wctx.len,
                                          fi_out) != 0) {
                fprintf(stderr,
                        "boltpack: Finder info for %s not applied: malformed "
                        "record\n", entry->name);
                rc = BP_ERR_PARTIAL;
            } else if (!identity_ok) {
                fprintf(stderr,
                        "boltpack: Finder info for %s not applied: %s\n",
                        entry->name, why != NULL ? why : "item unavailable");
                rc = BP_ERR_PARTIAL;
            } else if (fsetxattr(fd, APPLE_FINDERINFO_XATTR, fi_out,
                                 APPLE_FINDERINFO_SIZE, 0, 0) != 0) {
                fprintf(stderr,
                        "boltpack: cannot set Finder info on %s: %s "
                        "(errno %d)\n", entry->name, strerror(errno), errno);
                rc = BP_ERR_PARTIAL;
            } else if (mex->wctx.len >= MACOS_CLASSIC_META_SIZE_DATED) {
                /* Restored; an older archive's creation date is not. */
                g_classic_date_partial++;
                rc = BP_ERR_PARTIAL;
            }
            if (own_fd && fd >= 0) close(fd);
            if (parent_fd >= 0) close(parent_fd);
#else
            rc = BP_ERR_PARTIAL;
#endif /* __APPLE__ */
        }
        if (rc == BP_ERR_PARTIAL) ctx->partial_count++;
        free(mex);
        return rc;
    }

    /* --- Resource fork ------------------------------------------------ */
    if (entry->entry_type == BP_TYPE_RSRC) {
        rsrc_extract_t *rex = (rsrc_extract_t *)out;
        if (!ctx->subject_succeeded || strcmp(name, ctx->subject_name) != 0) {
            rc = BP_ERR_PARTIAL;
        }
        if (rc == BP_OK && rex->len > 0) {
#ifdef __APPLE__
            int fd = ctx->subject_fd;
            if (fd < 0 || !ctx->subject_identity_valid ||
                !extract_fd_matches_identity(fd, ctx->subject_device,
                                             ctx->subject_inode)) {
                fprintf(stderr,
                        "boltpack: resource fork for %s not applied: the "
                        "extracted file is not available or changed identity\n",
                        entry->name);
                rc = BP_ERR_PARTIAL;
            } else if (fsetxattr(fd, XATTR_RESOURCEFORK_NAME, rex->buf,
                                 (size_t)rex->len, 0, 0) != 0) {
                fprintf(stderr,
                        "boltpack: cannot set resource fork (%lu bytes) on "
                        "%s: %s (errno %d)\n", (unsigned long)rex->len,
                        entry->name, strerror(errno), errno);
                rc = BP_ERR_PARTIAL;
            }
#else
            fprintf(stderr,
                    "boltpack: resource fork for %s not applied: resource "
                    "forks can only be restored by the macOS build\n",
                    entry->name);
            rc = BP_ERR_PARTIAL;
#endif /* __APPLE__ */
        }
        free(rex->buf);
        free(rex);
        if (rc == BP_ERR_PARTIAL)
            ctx->partial_count++;
        return rc == BP_OK ? BP_OK : BP_ERR_PARTIAL;
    }

    /* --- Symlink ------------------------------------------------------- */
    if (entry->entry_type == BP_TYPE_SYMLINK) {
        FILE *fp = (FILE *)out->handle;
        mac_extract_output_t *output = (mac_extract_output_t *)out;
        char  target[4096];
        long  len;

        len = fseek(fp, 0, SEEK_END) == 0 ? ftell(fp) : -1;
        if (len > 0 && len < (long)sizeof(target)) {
            rewind(fp);
            if (fread(target, 1, (size_t)len, fp) == (size_t)len) {
                if (memchr(target, '\0', (size_t)len) != NULL) {
                    rc = BP_ERR_CORRUPT;
                } else {
                    target[len] = '\0';
                    /* Refuse targets that point outside the extraction root. */
                    if (!bp_symlink_target_is_safe(name, target)) {
                        fprintf(stderr,
                                "boltpack: skipping symlink with unsafe target: "
                                "%s -> %s\n", entry->name, target);
                        ctx->unsafe_count++;
                        ctx->partial_count++;
                        rc = BP_ERR_PARTIAL;
                    } else {
                        if (fclose(fp) != 0) rc = BP_ERR_IO;
                        fp = NULL;
                        if (rc == BP_OK)
                            rc = extract_publish_symlink(output, target,
                                                         ctx->force, entry, ctx);
                    }
                }
            } else rc = BP_ERR_IO;
        } else rc = BP_ERR_CORRUPT;
        if (fp != NULL && fclose(fp) != 0 &&
            (rc == BP_OK || rc == BP_ERR_PARTIAL)) rc = BP_ERR_IO;
        if (rc == BP_OK || rc == BP_ERR_PARTIAL)
            ctx->subject_succeeded = 1;
        if (output->parent_fd >= 0) close(output->parent_fd);
        free(output);
        return rc;
    }

    /* --- Regular file: close, set mtime ------------------------------- */
    {
        FILE *fp = (FILE *)out->handle;
        mac_extract_output_t *output = (mac_extract_output_t *)out;
        struct stat staged_stat;
        int retained_fd = -1;
        mode_t mask;

        if (fflush(fp) != 0) rc = BP_ERR_IO;
        if (fstat(fileno(fp), &staged_stat) != 0) rc = BP_ERR_IO;
        else {
            retained_fd = dup(fileno(fp));
            if (retained_fd < 0) rc = BP_ERR_IO;
        }
        mask = umask(0);
        (void)umask(mask);
        if (fchmod(fileno(fp), (mode_t)(0666 & ~mask)) != 0 &&
            (rc == BP_OK || rc == BP_ERR_PARTIAL))
            rc = BP_ERR_IO;
        if ((entry->flags & BP_ENTRY_FLAG_MTIME_VALID) &&
            extract_restore_fd_mtime(fileno(fp), entry->mtime) != BP_OK) {
            fprintf(stderr, "boltpack: cannot restore timestamp: %s\n",
                    entry->name);
            ctx->partial_count++;
            if (rc == BP_OK) rc = BP_ERR_PARTIAL;
        }
        if (fclose(fp) != 0 &&
            (rc == BP_OK || rc == BP_ERR_PARTIAL)) rc = BP_ERR_IO;
        if (rc == BP_OK || rc == BP_ERR_PARTIAL) {
            int commit_rc = 0;
            if (ctx->force)
                commit_rc = renameat(output->parent_fd, output->temporary,
                                     output->parent_fd, output->destination);
            else
                commit_rc = extract_commit_noreplace(output->parent_fd,
                                                      output->temporary,
                                                      output->destination);
            if (commit_rc != 0) {
                fprintf(stderr, "boltpack: cannot publish extracted file: %s\n",
                        entry->name);
                unlinkat(output->parent_fd, output->temporary, 0);
                rc = BP_ERR_IO;
            } else {
                ctx->subject_succeeded = 1;
                ctx->subject_device = staged_stat.st_dev;
                ctx->subject_inode = staged_stat.st_ino;
                ctx->subject_identity_valid = 1;
                ctx->subject_fd = retained_fd;
                retained_fd = -1;
            }
        } else {
            unlinkat(output->parent_fd, output->temporary, 0);
        }
        if (retained_fd >= 0) close(retained_fd);
        close(output->parent_fd);
        free(output);
    }
    return rc;
}

static int extract_run(const bp_volume_source_t *src, extract_ctx_t *ctx,
                       bp_progress_fn progress_fn)
{
    const char *root;
    int rc;
    rc = extract_preflight(src, ctx->out_dir);
    if (rc != BP_OK) return rc;
    if (!ctx->dry_run) {
        root = ctx->out_dir != NULL ? ctx->out_dir : ".";
        ctx->root_fd = extract_open_root(root);
        if (ctx->root_fd < 0) return BP_ERR_IO;
    }
    rc = cli_extract_volumes(src, extract_open, extract_done,
                                    progress_fn, ctx);
    if ((rc == BP_OK || rc == BP_ERR_PARTIAL) && ctx->open_error != BP_OK)
        rc = ctx->open_error;
    if (rc == BP_OK || rc == BP_ERR_PARTIAL) {
        extract_finish_file_mode(ctx);
        extract_finish_directories(ctx);
    }
    if (rc == BP_OK && ctx->partial_count != 0) rc = BP_ERR_PARTIAL;
    if (rc == BP_ERR_PARTIAL && ctx->partial_count == 0)
        ctx->partial_count = 1;
    return rc;
}

#ifdef BOLTPACK_NET
/* Extract a verified network-received archive using the macOS callbacks. */
int bp_frontend_extract_io(bp_io_t *aio, const char *out_dir, int force)
{
    extract_ctx_t ctx;
    bp_volume_source_t one;
    int rc;
    if (extract_ctx_init(&ctx) != BP_OK) return BP_ERR_NOMEM;
    ctx.out_dir = out_dir;
    ctx.force = force;
    bp_volume_source_one(&one, aio);
    rc = extract_run(&one, &ctx, NULL);
    extract_ctx_destroy(&ctx);
    return rc;
}
#endif

/* ---- test callback ----------------------------------------------------- */

typedef struct {
    bp_uint32 ok_count;
    bp_uint32 fail_count;
} test_ctx_t;

static void test_cb(const bp_entry_t *entry, int result, void *user_data)
{
    test_ctx_t *ctx = (test_ctx_t *)user_data;
    if (g_verbosity < VERB_SILENT) {
        printf("  testing: %s", entry->name);
        printf(result == BP_OK ? " OK\n" : " FAILED -- %s\n",
               bp_strerror(result));
    }
    if (result == BP_OK) ctx->ok_count++;
    else                 ctx->fail_count++;
}

/* ---- os_name / cpu_name ------------------------------------------------ */

static const char *os_name(bp_uint8 os)
{
    switch (os) {
    case BP_OS_UNKNOWN:   return "Unknown";
    case BP_OS_LINUX:     return "Linux";
    case BP_OS_MACOS9:    return "Mac OS 9";
    case BP_OS_MACOSX:    return "Mac OS X";
    case BP_OS_AMIGA_68K: return "AmigaOS (68k)";
    case BP_OS_AMIGA_PPC: return "AmigaOS (PPC)";
    case BP_OS_MORPHOS:   return "MorphOS";
    case BP_OS_AROS:      return "AROS";
    case BP_OS_DOS:       return "DOS";
    case BP_OS_WINDOWS:   return "Windows";
    case BP_OS_FREEBSD:   return "FreeBSD";
    case BP_OS_NETBSD:    return "NetBSD";
    case BP_OS_OPENBSD:   return "OpenBSD";
    case BP_OS_SOLARIS:   return "Solaris";
    case BP_OS_IRIX:      return "IRIX";
    case BP_OS_HPUX:      return "HP-UX";
    case BP_OS_AIX:       return "AIX";
    case BP_OS_ATARI:     return "Atari ST";
    case BP_OS_RISCOS:    return "RISC OS";
    case BP_OS_OS2:       return "OS/2";
    case BP_OS_BEOS:      return "BeOS/Haiku";
    case BP_OS_OPENVMS:   return "OpenVMS";
    case BP_OS_ZOS:       return "z/OS";
    case BP_OS_WASM:      return "WebAssembly";
    case BP_OS_NEXTSTEP:  return "NeXTSTEP";
    case BP_OS_QNX:       return "QNX";
    case BP_OS_PLAN9:     return "Plan 9";
    case BP_OS_TRU64:     return "Tru64 UNIX";
    case BP_OS_SCO:       return "SCO UNIX";
    case BP_OS_CPM86:     return "CP/M-86";
    case BP_OS_QL:        return "Sinclair QL";
    case BP_OS_WIN16:     return "Windows 3.x";
    case BP_OS_HURD:      return "GNU Hurd";
    case BP_OS_X68K:      return "Sharp X68000";
    default:              return "Unknown";
    }
}

static const char *cpu_name(bp_uint8 cpu)
{
    switch (cpu) {
    case BP_CPU_UNKNOWN:  return "Unknown";
    case BP_CPU_X86:      return "x86";
    case BP_CPU_X86_64:   return "x86-64";
    case BP_CPU_PPC32:    return "PowerPC";
    case BP_CPU_PPC64:    return "PowerPC 64";
    case BP_CPU_M68K:     return "Motorola 68k";
    case BP_CPU_ARM32:    return "ARM";
    case BP_CPU_ARM64:    return "ARM64";
    case BP_CPU_MIPS32:   return "MIPS";
    case BP_CPU_MIPS64:   return "MIPS64";
    case BP_CPU_SPARC:    return "SPARC";
    case BP_CPU_ALPHA:    return "Alpha";
    case BP_CPU_PARISC:   return "PA-RISC";
    case BP_CPU_RISCV32:  return "RISC-V 32";
    case BP_CPU_RISCV64:  return "RISC-V 64";
    case BP_CPU_SH:       return "SuperH";
    case BP_CPU_6502:     return "6502/65C816";
    case BP_CPU_Z80:      return "Z80";
    case BP_CPU_8086:     return "8086";
    case BP_CPU_E2K:      return "Elbrus (e2k)";
    case BP_CPU_ZARCH:    return "z/Architecture";
    case BP_CPU_SPARC64:  return "SPARC64";
    case BP_CPU_IA64:     return "Itanium";
    default:              return "Unknown";
    }
}

static const char *format_methods(const bp_uint32 *counts)
{
    static char buf[128];
    static const char * const names[4] = {"Stored", "BoltLite", "boltlz", "Fluff"};
    int pos = 0;
    int first = 1;
    int i;
    buf[0] = '\0';
    for (i = 0; i < 4; i++) {
        if (counts[i] == 0) continue;
        if (!first) { buf[pos++] = ','; buf[pos++] = ' '; }
        pos += sprintf(buf + pos, "%s (%lu)", names[i], (unsigned long)counts[i]);
        first = 0;
    }
    if (first) strcpy(buf, "none");
    return buf;
}

static int cmd_info(const char *archive_name)
{
    static bp_vol_files_t vf;
    bp_volume_source_t src;
    bp_archive_info_t info;
    int rc;

    if (vol_source_open(&vf, &src, archive_name, g_pause) != 0) return 1;
    rc = cli_info_volumes(&src, &info, NULL);
    vol_source_done(&vf);

    if (rc != BP_OK) {
        vol_report(&vf, rc, bp_strerror);
        return 1;
    }

    {
        bp_uint32 file_count = info.entry_count - info.dir_count;
        char origbuf[32], compbuf[32], arcbuf[32];

        format_size64(info.archive_size, arcbuf, sizeof(arcbuf));
        format_size64(info.total_original, origbuf, sizeof(origbuf));
        format_size64(info.total_compressed, compbuf, sizeof(compbuf));

        printf("Archive:        %s\n", archive_name);
        if (BP_FORMAT_IS_MICRO(info.version)) {
            printf("Format version: Micro 1.%u (0x%04X)\n", (unsigned)(info.version & 0xFFU), (unsigned)info.version);
        } else {
            printf("Format version: %u\n", (unsigned)info.version);
            printf("Created by:     BoltPack %u.%u\n",
                   (unsigned)info.creator_ver_major,
                   (unsigned)info.creator_ver_minor);
            printf("Creator OS:     %s\n", os_name(info.creator_os));
            printf("Creator CPU:    %s\n", cpu_name(info.creator_cpu));
        }
        printf("Method:         %s\n", format_methods(info.method_counts));
        if (info.volume_count > 1) {
            /* add up the volumes that are at hand */
            unsigned v, found = 0;
            bp_uint64 total = BP_UINT64_ZERO;
            for (v = 0; v + 1U < info.volume_count; v++) {
                char name[BP_VOL_PATH_MAX + 8];
                struct stat st;
                vol_numbered_name(&vf, v, name, sizeof(name));
                if (stat(name, &st) == 0 && st.st_size >= 0) {
                    total = bp_u64_add(total, bp_off_to_u64((bp_off_t)st.st_size));
                    found++;
                }
            }
            total = bp_u64_add(total, info.archive_size);
            format_size64(total, arcbuf, sizeof(arcbuf));
            printf("Volumes:        %u\n", (unsigned)info.volume_count);
            if (found + 1U == info.volume_count)
                printf("Archive size:   %s (all volumes)\n", arcbuf);
            else {
                format_size64(info.archive_size, arcbuf, sizeof(arcbuf));
                printf("Archive size:   %s in the last volume (%u of %u volumes at hand)\n",
                       arcbuf, found + 1U, (unsigned)info.volume_count);
            }
        } else {
            format_size64(info.archive_size, arcbuf, sizeof(arcbuf));
            printf("Archive size:   %s\n", arcbuf);
        }
        printf("Entries:        %lu (%lu file%s, %lu director%s)\n",
               (unsigned long)info.entry_count,
               (unsigned long)file_count, file_count == 1 ? "" : "s",
               (unsigned long)info.dir_count,
               info.dir_count == 1 ? "y" : "ies");
        printf("Original size:  %s\n", origbuf);
        printf("Compressed:     %s", compbuf);
        if (info.total_original.hi != 0 || info.total_original.lo != 0) {
            double orig_d = (double)info.total_original.lo
                          + (double)info.total_original.hi * 4294967296.0;
            double comp_d = (double)info.total_compressed.lo
                          + (double)info.total_compressed.hi * 4294967296.0;
            printf(" (%.0f%%)", (orig_d > 0.0) ? (comp_d / orig_d * 100.0) : 0.0);
        }
        printf("\n");
    }
    return 0;
}

/* ---- cmd_delete -------------------------------------------------------- */

static int cmd_delete(int argc, char **argv)
{
    const char *archive_name;
    const char **del_names;
    int del_count;
    FILE *src_fp, *dst_fp;
    bp_io_t src_io, dst_io;
    char tmp_name[4096];
    struct stat snapshot, opened;
    mode_t stage_mode;
    int stage_fd;
    bp_uint32 deleted = 0;
    int rc, close_rc;
#ifdef BOLTPACK_ENCRYPTION
    int enc_refuse = 0;
#endif

    if (argc < 2) {
        fprintf(stderr, "boltpack: delete requires archive name and file(s)\n");
        return 1;
    }
    archive_name = argv[0];
    del_names    = (const char **)&argv[1];
    del_count    = argc - 1;

    if ((rc = archive_mode_for_stage(archive_name, &stage_mode, &snapshot, 1)) != 0) {
        if (rc != -2)
            fprintf(stderr, "boltpack: archive must be a regular file: %s\n",
                    archive_name);
        return 1;
    }
    src_fp = fopen(archive_name, "rb");
    if (!src_fp || fstat(fileno(src_fp), &opened) != 0 ||
        opened.st_dev != snapshot.st_dev || opened.st_ino != snapshot.st_ino) {
        fprintf(stderr, "boltpack: cannot open: %s\n", archive_name);
        if (src_fp) fclose(src_fp);
        return 1;
    }
    stage_fd = make_archive_stage(archive_name, tmp_name, sizeof(tmp_name));
    if (stage_fd < 0) {
        fprintf(stderr, "boltpack: cannot create temp file beside archive\n");
        fclose(src_fp);
        return 1;
    }
    dst_fp = fdopen(stage_fd, "w+b");
    if (!dst_fp) {
        close(stage_fd);
        unlink(tmp_name);
        fclose(src_fp);
        fprintf(stderr, "boltpack: cannot open temp file stream\n");
        return 1;
    }

    bp_io_from_file(&src_io, src_fp);
    bp_io_from_file(&dst_io, dst_fp);
#ifdef BOLTPACK_ENCRYPTION
    if (enc_delete_policy(&src_io)) {
        fclose(src_fp);
        fclose(dst_fp);
        remove(tmp_name);
        return 1;
    }
#endif
    rc = bp_archive_delete(&src_io, &dst_io, del_names, (bp_uint32)del_count,
                           &deleted);
#ifdef BOLTPACK_ENCRYPTION
    enc_refuse = rc == BP_ERR_VERSION && archive_is_encrypted(&src_io);   /* before the source is closed */
#endif
    close_rc = fclose(src_fp) == 0 ? BP_OK : BP_ERR_IO;

    if (rc == BP_ERR_VOLUME) {
        fprintf(stderr,
                "boltpack: %s is part of a multi-volume archive; delete works on single-volume archives only\n",
                archive_name);
        fclose(dst_fp);
        remove(tmp_name);
        return 1;
    }
#ifdef BOLTPACK_ENCRYPTION
    if (enc_refuse) {
        fprintf(stderr, "boltpack: entries cannot be deleted from an encrypted archive; create a new archive with the files you want to keep\n");
        fclose(dst_fp);
        remove(tmp_name);
        return 1;
    }
#endif
    if (rc != BP_OK) {
        fprintf(stderr, "boltpack: delete failed: %s\n", bp_strerror(rc));
        fclose(dst_fp);
        remove(tmp_name);
        return 1;
    }
    if (close_rc != BP_OK) {
        fprintf(stderr, "boltpack: cannot close source archive\n");
        fclose(dst_fp);
        remove(tmp_name);
        return 1;
    }
    if (deleted == 0) {
        fprintf(stderr, "boltpack: no matching entries found\n");
        fclose(dst_fp);
        remove(tmp_name);
        return 1;
    }
    close_rc = BP_OK;
    if (fchmod(fileno(dst_fp), stage_mode) != 0) close_rc = BP_ERR_IO;
    if (fflush(dst_fp) != 0) close_rc = BP_ERR_IO;
    if (fclose(dst_fp) != 0) close_rc = BP_ERR_IO;
    if (close_rc != BP_OK) {
        fprintf(stderr, "boltpack: cannot finish temporary archive\n");
        remove(tmp_name);
        return 1;
    }
    if (!archive_target_unchanged(archive_name, &snapshot) ||
        rename(tmp_name, archive_name) != 0) {
        fprintf(stderr, "boltpack: cannot replace archive\n");
        remove(tmp_name);
        return 1;
    }
    stage_done();
    if (g_verbosity < VERB_SILENT)
        printf("%lu entr%s deleted\n",
               (unsigned long)deleted, deleted == 1 ? "y" : "ies");
    return 0;
}

/* ---- cmd_add ----------------------------------------------------------- */

static int cmd_add(int argc, char **argv, bp_uint32 block_size, bp_uint8 method,
                   int level, int interchange_profile,
                   int macos_target_profile, int classic_hfs_profile,
                   int amiga_profile, int dos_profile)
{
    const char *archive_name;
    FILE *src_fp, *fp;
    bp_io_t io;
    bp_archive_t ar;
    char tmp_name[4096];
    struct stat snapshot, opened;
    mode_t stage_mode;
    int stage_fd;
    int rc, i, ar_open;
#ifdef BOLTPACK_ENCRYPTION
    int enc_add = 0;
#endif

    if (argc < 2) {
        fprintf(stderr, "boltpack: add requires archive name and files\n");
        return 1;
    }
    archive_name = argv[0];

    if ((rc = archive_mode_for_stage(archive_name, &stage_mode, &snapshot, 1)) != 0) {
        if (rc != -2)
            fprintf(stderr, "boltpack: archive must be a regular file: %s\n",
                    archive_name);
        return 1;
    }

    rc = bp_compress_init();
    if (rc != BP_OK) {
        fprintf(stderr, "boltpack: compression init failed: %s\n",
                bp_strerror(rc));
        return 1;
    }
    src_fp = fopen(archive_name, "rb");
    if (!src_fp || fstat(fileno(src_fp), &opened) != 0 ||
        opened.st_dev != snapshot.st_dev || opened.st_ino != snapshot.st_ino) {
        fprintf(stderr, "boltpack: cannot open: %s\n", archive_name);
        if (src_fp) fclose(src_fp);
        return 1;
    }
    stage_fd = make_archive_stage(archive_name, tmp_name, sizeof(tmp_name));
    if (stage_fd < 0) {
        fprintf(stderr, "boltpack: cannot create temp file beside archive\n");
        fclose(src_fp);
        return 1;
    }
    fp = fdopen(stage_fd, "w+b");
    if (!fp) {
        close(stage_fd);
        unlink(tmp_name);
        fclose(src_fp);
        fprintf(stderr, "boltpack: cannot open temp file stream\n");
        return 1;
    }
    rc = copy_archive_stream(src_fp, fp);
    if (fclose(src_fp) != 0) rc = BP_ERR_IO;
    if (fflush(fp) != 0 || fseeko(fp, 0, SEEK_SET) != 0) rc = BP_ERR_IO;
    if (rc != BP_OK) {
        fprintf(stderr, "boltpack: cannot copy archive to temporary file\n");
        fclose(fp);
        unlink(tmp_name);
        return 1;
    }
    bp_io_from_file(&io, fp);
#ifdef BOLTPACK_ENCRYPTION
    rc = enc_add_open(&ar, &io, &method, level, interchange_profile,
                      macos_target_profile || classic_hfs_profile || amiga_profile ||
                      dos_profile != MAC_DOS_PROFILE_NONE || g_mac_auto_profile != TARGET_PROFILE_NONE ||
                      g_mac_utf8_profile != TARGET_PROFILE_NONE, &enc_add);
    if (rc == BP_OK && !enc_add)
        rc = bp_archive_open_append(&ar, &io, block_size, method);
#else
    rc = bp_archive_open_append(&ar, &io, block_size, method);
#endif
    if (rc == BP_ERR_VOLUME) {
        fprintf(stderr,
                "boltpack: %s is part of a multi-volume archive; add works on single-volume archives only\n",
                archive_name);
        fclose(fp);
        unlink(tmp_name);
        return 1;
    }
    if (rc != BP_OK) {
        fprintf(stderr, "boltpack: %s\n", bp_strerror(rc));
        fclose(fp);
        unlink(tmp_name);
        return 1;
    }
    ar_open = 1;
    if (g_target_cpm86 && mac_cpm86_archive_size_check(fp) != BP_OK) {
        fprintf(stderr, "boltpack: existing archive exceeds CP/M-86 2 GiB limit\n");
        goto add_failed;
    }
    if (interchange_profile) {
        rc = bp_archive_use_profile(&ar, BP_PROFILE_INTERCHANGE_1);
        if (rc != BP_OK) {
            fprintf(stderr,
                    "boltpack: archive does not meet Interchange Profile 1 limits: %s\n",
                    bp_strerror(rc));
            goto add_failed;
        }
        if (method == BP_METHOD_STORED) ar.method = BP_METHOD_STORED;
    }
    if (level > 0) ar.method_level = (bp_uint8)level;
    bp_archive_set_log(&ar, cli_log_stderr, NULL);
    if (g_mac_utf8_profile != TARGET_PROFILE_NONE) {
        add_job_list_t jobs;
        memset(&jobs, 0, sizeof(jobs));
        rc = BP_OK;
        for (i = 1; i < argc && rc == BP_OK; i++)
            rc = mac_auto_collect(&jobs, argv[i], clean_path(argv[i]));
        if (rc == BP_OK)
            rc = mac_utf8_target_preflight(&jobs, &ar, method,
                        block_size == 0 ? ar.block_size : block_size);
        g_mac_auto_write_jobs = 1;
        for (i = 0; i < jobs.count && rc == BP_OK; i++)
            rc = add_path(&ar, jobs.items[i].path, jobs.items[i].arcname);
        g_mac_auto_write_jobs = 0;
        free_job_list(&jobs);
        if (rc != BP_OK) {
            fprintf(stderr,
                    "boltpack: UTF-8 target profile preflight failed: %s\n",
                    bp_strerror(rc));
            goto add_failed;
        }
    } else {
        for (i = 1; i < argc; i++) {
            const char *path    = argv[i];
            const char *arcname = clean_path(path);
            rc = add_path(&ar, path, arcname);
            if (rc != BP_OK) {
                fprintf(stderr, "boltpack: error adding %s: %s\n", path,
                        bp_strerror(rc));
                goto add_failed;
            }
        }
    }
    if (macos_target_profile) {
        rc = mac_target_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr, "boltpack: macOS target profile preflight failed: %s\n",
                    bp_strerror(rc));
            goto add_failed;
        }
    }
    if (classic_hfs_profile) {
        rc = mac_classic_hfs_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr,
                    "boltpack: Classic HFS target profile preflight failed: %s\n",
                    bp_strerror(rc));
            goto add_failed;
        }
    }
    if (amiga_profile) {
        rc = mac_amiga_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr,
                    "boltpack: AmigaOS 68k target profile preflight failed: %s\n",
                    bp_strerror(rc));
            goto add_failed;
        }
    }
    if (dos_profile != MAC_DOS_PROFILE_NONE) {
        rc = mac_dos_profile_preflight(&ar, dos_profile);
        if (rc != BP_OK) {
            fprintf(stderr,
                    "boltpack: %s target profile preflight failed: %s\n",
                    mac_dos_profile_name(dos_profile), bp_strerror(rc));
            goto add_failed;
        }
    }
    if (g_target_cpm86) {
        rc = mac_cpm86_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr, "boltpack: CP/M-86 target profile preflight failed: %s\n",
                    bp_strerror(rc));
            goto add_failed;
        }
    }
    if (g_target_atari) {
        rc = mac_atari_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr, "boltpack: Atari ST target profile preflight failed: %s\n",
                    bp_strerror(rc));
            goto add_failed;
        }
    }
    if (g_target_ql) {
        rc = mac_ql_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr, "boltpack: Sinclair QL target profile preflight failed: %s\n",
                    bp_strerror(rc));
            goto add_failed;
        }
    }
    if (g_target_riscos) {
        rc = mac_riscos_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr, "boltpack: RISC OS target profile preflight failed: %s\n",
                    bp_strerror(rc));
            goto add_failed;
        }
    }
    if (g_target_x68000) {
        rc = mac_x68000_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr, "boltpack: X68000 target profile preflight failed: %s\n", bp_strerror(rc));
            goto add_failed;
        }
    }
    rc = cli_finalize(&ar);
    if (rc == BP_OK) {
        /* The rewritten archive ends at the new trailer; drop anything the old one left beyond it (as the Linux CLI does). */
        bp_uint64 final_size;
        bp_off_t final_off;
        rc = cli_output_size(&ar, &final_size);
        final_off = bp_u64_to_off(final_size);
        if (rc == BP_OK && (final_off < 0 || fflush(fp) != 0 || ftruncate(fileno(fp), (off_t)final_off) != 0))
            rc = BP_ERR_IO;
    }
    if (rc == BP_OK && g_target_cpm86)
        rc = mac_cpm86_archive_size_check(fp);
    bp_archive_close(&ar);
    if (rc != BP_OK) {
        fprintf(stderr, "boltpack: finalize failed: %s\n", bp_strerror(rc));
        ar_open = 0;
        goto add_failed;
    }
    nattr_report_create();
    ar_open = 0;
    rc = BP_OK;
    if (fchmod(fileno(fp), stage_mode) != 0) rc = BP_ERR_IO;
    if (fflush(fp) != 0) rc = BP_ERR_IO;
    if (fclose(fp) != 0) rc = BP_ERR_IO;
    if (rc != BP_OK) {
        fprintf(stderr, "boltpack: cannot finish temporary archive\n");
        unlink(tmp_name);
        return 1;
    }
    if (!archive_target_unchanged(archive_name, &snapshot) ||
        rename(tmp_name, archive_name) != 0) {
        fprintf(stderr, "boltpack: cannot replace archive\n");
        unlink(tmp_name);
        return 1;
    }
    stage_done();
    if (g_verbosity < VERB_SILENT)
        printf("%d file%s added\n", argc - 1, (argc - 1) == 1 ? "" : "s");
    return 0;

add_failed:
#ifdef BOLTPACK_ENCRYPTION
    enc_writer_abandon();
#endif
    if (ar_open) bp_archive_close(&ar);
    fclose(fp);
    unlink(tmp_name);
    return 1;
}

/* ---- cmd_create -------------------------------------------------------- */

static bp_vol_files_t g_create_vf;

/* Abandon an unfinished create: close and remove the staging archive, and
 * remove the volumes already written. */
static void create_abort(FILE *fp, const char *tmp_name)
{
#ifdef BOLTPACK_ENCRYPTION
    enc_writer_abandon();
#endif
    if (fp != NULL) fclose(fp);
    if (tmp_name[0] != '\0') unlink(tmp_name);
    if (g_volume_mode) vol_remove_written(&g_create_vf);
}

static int cmd_create(int argc, char **argv, bp_uint32 block_size,
                      bp_uint8 method, int level, int interchange_profile,
                      int macos_target_profile, int classic_hfs_profile,
                      int amiga_profile, int dos_profile)
{
    const char *archive_name;
    FILE *fp = NULL;
    char tmp_name[4096];
    struct stat snapshot;
    mode_t stage_mode = 0;
    int stage_fd;
    bp_io_t aio;
    bp_archive_t ar;
    bp_volume_sink_t vsink;
    bp_vol_files_t *vf = &g_create_vf;
    int rc, i;
    clock_t start;
    double elapsed;

#ifdef BOLTPACK_NET
    bp_net_cli_strip_create_args(&argc, argv);
    if ((g_volume_mode || g_create_micro) && g_send_target != NULL) {
        fprintf(stderr, "boltpack: --send cannot be combined with -v or --micro\n");
        return 1;
    }
#endif

    if (argc < 2) {
        fprintf(stderr, "boltpack: create requires archive name and files\n");
        return 1;
    }
    archive_name = argv[0];
    tmp_name[0] = '\0';
    memset(&snapshot, 0, sizeof(snapshot));

    if (!g_volume_mode &&
        archive_mode_for_stage(archive_name, &stage_mode, &snapshot, 0) != 0) {
        fprintf(stderr, "boltpack: archive target is not a regular file: %s\n",
                archive_name);
        return 1;
    }

    rc = bp_compress_init();
    if (rc != BP_OK) {
        fprintf(stderr, "boltpack: compression init failed: %s\n",
                bp_strerror(rc));
        return 1;
    }
    if (g_volume_mode) {
        /* Volumes are written straight to their directory (or media), each
         * under a temporary name until it is complete. */
        memset(vf, 0, sizeof(*vf));
        if (vol_files_init(vf, archive_name) != 0 ||
            vol_has_number_ext(archive_name)) {
            fprintf(stderr,
                    "boltpack: %s cannot name a volume set (use a name such as backup.bolt)\n",
                    archive_name);
            return 1;
        }
        vf->pause = g_pause;
        vol_sink_init(vf, &vsink);
#ifdef BOLTPACK_ENCRYPTION
        if (g_enc_encrypt) {
            memset(&ar, 0, sizeof(ar));
            ar.method = method;
            ar.block_size = block_size;
            rc = enc_open_writer(&vsink, g_volume_size, NULL, block_size, method, level);
        } else
#endif
        rc = bp_archive_create_volumes(&ar, &vsink, g_volume_size,
                                       interchange_profile ? BP_BLOCK_16K : block_size,
                                       interchange_profile ? BP_METHOD_BOLTLITE : method);
        if (rc == BP_OK && interchange_profile) {
            rc = bp_archive_use_profile(&ar, BP_PROFILE_INTERCHANGE_1);
            if (rc != BP_OK) bp_archive_close(&ar);
        }
        if (rc != BP_OK) {
            if (vf->aborted || vf->problem[0])
                vol_report(vf, rc, bp_strerror);
            else
                fprintf(stderr, "boltpack: %s\n", bp_strerror(rc));
            return 1;
        }
    } else {
        stage_fd = make_archive_stage(archive_name, tmp_name, sizeof(tmp_name));
        if (stage_fd < 0) {
            fprintf(stderr, "boltpack: cannot create temporary archive beside: %s\n",
                    archive_name);
            return 1;
        }
        fp = fdopen(stage_fd, "w+b");
        if (!fp) {
            close(stage_fd);
            unlink(tmp_name);
            fprintf(stderr, "boltpack: cannot open temporary archive stream\n");
            return 1;
        }
        bp_io_from_file(&aio, fp);
#ifdef BOLTPACK_ENCRYPTION
        if (g_enc_encrypt) {
            memset(&ar, 0, sizeof(ar));
            ar.method = method;
            ar.block_size = block_size;
            rc = enc_open_writer(NULL, bp_u64_from_u32(0), &aio, block_size, method, level);
        } else
#endif
        if (g_create_micro)
            rc = bp_archive_create_micro(&ar, &aio, block_size, method);
        else
            rc = interchange_profile
                ? bp_archive_create_profile(&ar, &aio, BP_PROFILE_INTERCHANGE_1)
                : bp_archive_create(&ar, &aio, block_size, method);
        if (rc != BP_OK) {
            fprintf(stderr, "boltpack: %s\n", bp_strerror(rc));
            create_abort(fp, tmp_name); return 1;
        }
    }
    if (interchange_profile && method == BP_METHOD_STORED)
        ar.method = BP_METHOD_STORED;
    if (level > 0) ar.method_level = (bp_uint8)level;
    bp_archive_set_log(&ar, cli_log_stderr, NULL);

    start = clock();
    if (g_mac_report_profile != TARGET_PROFILE_NONE ||
        g_mac_utf8_profile != TARGET_PROFILE_NONE || g_micro_profile != TARGET_PROFILE_NONE) {
        add_job_list_t jobs;
        memset(&jobs, 0, sizeof(jobs));
        rc = BP_OK;
        for (i = 1; i < argc && rc == BP_OK; i++) {
            const char *path = argv[i];
            const char *name = clean_path(path);
            char source[4096];
            if (g_micro_profile != TARGET_PROFILE_NONE) {
                size_t length = strlen(path);
                if (length >= sizeof source) { rc = BP_ERR_NAME_TOO_LONG; break; }
                memcpy(source, path, length + 1U);
                while (length && source[length - 1] == '/') source[--length] = '\0';
                path = source;
                name = strrchr(path, '/');
                name = name ? name + 1 : path;
            }
            rc = mac_auto_collect(&jobs, path, name);
        }
        if (rc == BP_OK && g_micro_profile != TARGET_PROFILE_NONE) {
            const char *bad_name;
            rc = bp_micro_target_preflight(&jobs, g_micro_profile, &bad_name);
            if (bad_name)
                fprintf(stderr, "boltpack: path cannot be stored for this Micro target: %s\n", bad_name);
            else if (rc == BP_ERR_PARTIAL)
                fprintf(stderr, "boltpack: Micro target paths collide ignoring ASCII case\n");
        }
        if (rc == BP_OK && g_mac_auto_profile != TARGET_PROFILE_NONE)
            rc = target_auto_rename_jobs(&jobs, g_mac_auto_profile);
        if (rc == BP_OK && g_mac_report_profile != TARGET_PROFILE_NONE &&
            (unsigned long)jobs.count >=
            (g_mac_report_profile == TARGET_PROFILE_CPM86_83 ? 256UL : 65535UL))
            rc = BP_ERR_OVERFLOW;
        if (rc == BP_OK && g_mac_utf8_profile != TARGET_PROFILE_NONE)
            rc = mac_utf8_target_preflight(&jobs, NULL, ar.method,
                                           ar.block_size);
        g_mac_auto_write_jobs = 1;
        for (i = 0; i < jobs.count && rc == BP_OK; i++)
            rc = add_path(&ar, jobs.items[i].path, jobs.items[i].arcname);
        g_mac_auto_write_jobs = 0;
        if (rc == BP_OK && g_mac_report_profile != TARGET_PROFILE_NONE)
            rc = add_target_name_report(&ar, &jobs, g_mac_report_profile);
        free_job_list(&jobs);
        if (rc != BP_OK) {
            if (g_volume_mode && (vf->aborted || vf->problem[0]))
                vol_report(vf, rc, bp_strerror);
            else
                fprintf(stderr, "boltpack: error preparing target archive: %s\n", bp_strerror(rc));
            bp_archive_close(&ar); create_abort(fp, tmp_name); return 1;
        }
    } else {
        for (i = 1; i < argc; i++) {
            const char *path = argv[i];
            const char *arcname = clean_path(path);
            rc = add_path(&ar, path, arcname);
            if (rc != BP_OK) {
                if (g_volume_mode && (vf->aborted || vf->problem[0]))
                    vol_report(vf, rc, bp_strerror);
                else
                    fprintf(stderr, "boltpack: error adding %s: %s\n", path,
                            bp_strerror(rc));
                bp_archive_close(&ar); create_abort(fp, tmp_name); return 1;
            }
        }
    }
    if (macos_target_profile) {
        rc = mac_target_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr, "boltpack: macOS target profile preflight failed: %s\n",
                    bp_strerror(rc));
            bp_archive_close(&ar); create_abort(fp, tmp_name); return 1;
        }
    }
    if (classic_hfs_profile) {
        rc = mac_classic_hfs_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr,
                    "boltpack: Classic HFS target profile preflight failed: %s\n",
                    bp_strerror(rc));
            bp_archive_close(&ar); create_abort(fp, tmp_name); return 1;
        }
    }
    if (amiga_profile) {
        rc = mac_amiga_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr,
                    "boltpack: AmigaOS 68k target profile preflight failed: %s\n",
                    bp_strerror(rc));
            bp_archive_close(&ar); create_abort(fp, tmp_name); return 1;
        }
    }
    if (dos_profile != MAC_DOS_PROFILE_NONE) {
        rc = mac_dos_profile_preflight(&ar, dos_profile);
        if (rc != BP_OK) {
            fprintf(stderr,
                    "boltpack: %s target profile preflight failed: %s\n",
                    mac_dos_profile_name(dos_profile), bp_strerror(rc));
            bp_archive_close(&ar); create_abort(fp, tmp_name); return 1;
        }
    }
    if (g_target_cpm86) {
        rc = mac_cpm86_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr, "boltpack: CP/M-86 target profile preflight failed: %s\n",
                    bp_strerror(rc));
            bp_archive_close(&ar); create_abort(fp, tmp_name); return 1;
        }
    }
    if (g_target_atari) {
        rc = mac_atari_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr, "boltpack: Atari ST target profile preflight failed: %s\n",
                    bp_strerror(rc));
            bp_archive_close(&ar); create_abort(fp, tmp_name); return 1;
        }
    }
    if (g_target_ql) {
        rc = mac_ql_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr, "boltpack: Sinclair QL target profile preflight failed: %s\n",
                    bp_strerror(rc));
            bp_archive_close(&ar); create_abort(fp, tmp_name); return 1;
        }
    }
    if (g_target_riscos) {
        rc = mac_riscos_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr, "boltpack: RISC OS target profile preflight failed: %s\n",
                    bp_strerror(rc));
            bp_archive_close(&ar); create_abort(fp, tmp_name); return 1;
        }
    }
    if (g_target_x68000) {
        rc = mac_x68000_profile_preflight(&ar);
        if (rc != BP_OK) {
            fprintf(stderr, "boltpack: X68000 target profile preflight failed: %s\n", bp_strerror(rc));
            bp_archive_close(&ar); create_abort(fp, tmp_name); return 1;
        }
    }
    rc = cli_finalize(&ar);
    if (rc == BP_OK && g_target_cpm86 && !g_volume_mode)
        rc = mac_cpm86_archive_size_check(fp);
    if (rc != BP_OK) {
        if (g_volume_mode && (vf->aborted || vf->problem[0]))
            vol_report(vf, rc, bp_strerror);
        else
            fprintf(stderr, "boltpack: finalize failed: %s\n", bp_strerror(rc));
        bp_archive_close(&ar); create_abort(fp, tmp_name); return 1;
    }
    nattr_report_create();
    if (g_volume_mode) vol_remove_stale(vf, vf->written);

    elapsed = (double)(clock() - start) / (double)CLOCKS_PER_SEC;

    if (g_verbosity < VERB_SILENT) {
        bp_uint64 total_orig = {0, 0};
        bp_uint64 total_comp = {0, 0};
        char numbuf[32], speedbuf[64];
        bp_uint32 file_count = 0, dir_count = 0, j;

        for (j = 0; j < ar.entries_written; j++) {
            if (ar.entry_list[j].entry_type == BP_TYPE_DIR) dir_count++;
            else                                            file_count++;
            total_orig = bp_u64_add(total_orig, ar.entry_list[j].original_size);
            total_comp = bp_u64_add(total_comp, ar.entry_list[j].compressed_size);
        }
        format_size64(total_orig, numbuf, sizeof(numbuf));
        printf("%lu file%s, %lu director%s, %s",
               (unsigned long)file_count, file_count == 1 ? "" : "s",
               (unsigned long)dir_count,  dir_count  == 1 ? "y" : "ies",
               numbuf);
        if (!bp_u64_is_zero(total_orig) && !bp_u64_is_zero(total_comp)) {
            double orig_d = (double)total_orig.lo + (double)total_orig.hi * 4294967296.0;
            double comp_d = (double)total_comp.lo + (double)total_comp.hi * 4294967296.0;
            char compbuf[32];
            format_size64(total_comp, compbuf, sizeof(compbuf));
            printf(", %.0f%% (%s)", (orig_d > 0.0) ? (comp_d / orig_d * 100.0) : 0.0, compbuf);
        }
        if (elapsed > 0.0) {
            double orig_d = (double)total_orig.lo + (double)total_orig.hi * 4294967296.0;
            printf(", %.2fs", elapsed);
            format_speed(orig_d / elapsed, speedbuf, sizeof(speedbuf));
            printf(", %s", speedbuf);
        }
        printf("\n");
    }
    bp_archive_close(&ar);
    if (g_volume_mode) {
        if (g_verbosity < VERB_SILENT) {
            char first[BP_VOL_PATH_MAX + 8];
            vol_numbered_name(vf, 0, first, sizeof(first));
            if (vf->written <= 1)
                printf("1 volume (up to %s): %s\n", g_volume_size_text, archive_name);
            else
                printf("%u volumes (up to %s each): %s ... %s\n", vf->written,
                       g_volume_size_text, first, archive_name);
        }
        return 0;
    }
    rc = BP_OK;
    if (fchmod(fileno(fp), stage_mode) != 0) rc = BP_ERR_IO;
    if (fflush(fp) != 0) rc = BP_ERR_IO;
    if (fclose(fp) != 0) rc = BP_ERR_IO;
    if (rc != BP_OK) {
        fprintf(stderr, "boltpack: cannot finish temporary archive\n");
        unlink(tmp_name);
        return 1;
    }
    if (snapshot.st_ino != 0 &&
        !archive_target_unchanged(archive_name, &snapshot)) {
        fprintf(stderr, "boltpack: archive target changed during creation\n");
        unlink(tmp_name);
        return 1;
    }
    if (rename(tmp_name, archive_name) != 0) {
        fprintf(stderr, "boltpack: cannot publish archive: %s\n",
                strerror(errno));
        unlink(tmp_name);
        return 1;
    }
    stage_done();
#ifdef BOLTPACK_NET
    if (bp_net_cli_maybe_send(archive_name) != 0) {
        fprintf(stderr,
                "boltpack: archive saved locally but network send failed\n");
        return 1;
    }
#endif
    return 0;
}

/* ---- cmd_list ---------------------------------------------------------- */

static int cmd_list(const char *archive_name)
{
    static bp_vol_files_t vf;
    bp_volume_source_t src;
    int rc;
    list_ctx_t ctx;

    if (vol_source_open(&vf, &src, archive_name, g_pause) != 0) return 1;
    printf("%10s %10s  %s  %s\n", "Size", "Compressed", "Type", "Name");

    memset(&ctx, 0, sizeof(ctx));
    rc = cli_list_volumes(&src, list_cb, &ctx);
    vol_source_done(&vf);
    if (rc != BP_OK) {
        vol_report(&vf, rc, bp_strerror);
        return 1;
    }
    {
        char origbuf[32], compbuf[32];
        format_size64(ctx.total_orig, origbuf, sizeof(origbuf));
        format_size64(ctx.total_comp, compbuf, sizeof(compbuf));
        printf("%lu file%s, %lu director%s, %s",
               (unsigned long)ctx.file_count, ctx.file_count == 1 ? "" : "s",
               (unsigned long)ctx.dir_count,  ctx.dir_count  == 1 ? "y" : "ies",
               origbuf);
        if (!bp_u64_is_zero(ctx.total_orig) && !bp_u64_is_zero(ctx.total_comp)) {
            double orig_d = (double)ctx.total_orig.lo + (double)ctx.total_orig.hi * 4294967296.0;
            double comp_d = (double)ctx.total_comp.lo + (double)ctx.total_comp.hi * 4294967296.0;
            printf(", %.0f%% (%s)", (orig_d > 0.0) ? (comp_d / orig_d * 100.0) : 0.0, compbuf);
        }
        printf("\n");
    }
    return 0;
}

/* ---- cmd_extract ------------------------------------------------------- */

static int cmd_extract(const char *archive_name, const char *out_dir,
                       int force, int dry_run)
{
    static bp_vol_files_t vf;
    bp_volume_source_t src;
    extract_ctx_t ctx;
    int rc;
    clock_t start;
    double elapsed;

    rc = bp_compress_init();
    if (rc != BP_OK) {
        fprintf(stderr, "boltpack: compression init failed: %s\n",
                bp_strerror(rc));
        return 1;
    }
    if (vol_source_open(&vf, &src, archive_name, g_pause) != 0) return 1;
    if (!vf.interactive) {
        /* Nobody can be asked for media: make sure every volume is here
         * before anything is written. */
        bp_archive_info_t vinfo;
        rc = cli_info_volumes(&src, &vinfo, NULL);
        vol_source_done(&vf);
        if (rc == BP_OK && !vol_all_present(&vf, vinfo.volume_count))
            return 1;
    }
    if (extract_ctx_init(&ctx) != BP_OK) {
        fprintf(stderr, "boltpack: out of memory preparing extraction\n");
        vol_source_done(&vf);
        return 1;
    }
    ctx.out_dir  = out_dir;
    ctx.force    = force;
    ctx.dry_run  = dry_run;
    start = clock();

    rc = extract_run(&src, &ctx,
                     g_verbosity == VERB_DEFAULT ? progress_cb : NULL);
    vol_source_done(&vf);
    if ((rc == BP_OK || rc == BP_ERR_PARTIAL) && ctx.open_error != BP_OK)
        rc = ctx.open_error;
    if (rc == BP_OK || rc == BP_ERR_PARTIAL) {
        extract_finish_file_mode(&ctx);
        extract_finish_directories(&ctx);
    }
    if (rc == BP_OK && ctx.partial_count != 0) rc = BP_ERR_PARTIAL;
    nattr_report_extract();
    if (rc != BP_OK) {
        if (rc == BP_ERR_PARTIAL)
            fprintf(stderr, "boltpack: extraction completed with partial preservation (%lu item%s affected)\n",
                    (unsigned long)ctx.partial_count,
                    ctx.partial_count == 1 ? "" : "s");
        else
            vol_report(&vf, rc, bp_strerror);
        extract_ctx_destroy(&ctx);
        return 1;
    }
    elapsed = (double)(clock() - start) / (double)CLOCKS_PER_SEC;
    if (g_verbosity < VERB_SILENT) {
        printf("%lu file%s, %lu director%s",
               (unsigned long)ctx.file_count, ctx.file_count == 1 ? "" : "s",
               (unsigned long)ctx.dir_count,  ctx.dir_count  == 1 ? "y" : "ies");
        if (elapsed > 0.0) printf(", %.2fs", elapsed);
        printf("\n");
    }
    if (ctx.unsafe_count != 0) {
        fprintf(stderr,
                "boltpack: %lu entr%s skipped (unsafe name or link target)\n",
                (unsigned long)ctx.unsafe_count,
                ctx.unsafe_count == 1 ? "y" : "ies");
    }
    extract_ctx_destroy(&ctx);
    return 0;
}

/* ---- cmd_test ---------------------------------------------------------- */

static int cmd_test(const char *archive_name)
{
    static bp_vol_files_t vf;
    bp_volume_source_t src;
    test_ctx_t ctx;
    int rc;

    rc = bp_compress_init();
    if (rc != BP_OK) {
        fprintf(stderr, "boltpack: compression init failed: %s\n",
                bp_strerror(rc));
        return 1;
    }
    if (vol_source_open(&vf, &src, archive_name, g_pause) != 0) return 1;
    memset(&ctx, 0, sizeof(ctx));
    rc = cli_test_volumes(&src, test_cb, &ctx, NULL, NULL);
    vol_source_done(&vf);

    if (rc != BP_OK && rc != BP_ERR_CHECKSUM) {
        vol_report(&vf, rc, bp_strerror);
        return 1;
    }
    if (g_verbosity < VERB_SILENT) {
        printf("\n%lu file%s OK",
               (unsigned long)ctx.ok_count, ctx.ok_count == 1 ? "" : "s");
        if (ctx.fail_count > 0)
            printf(", %lu file%s FAILED",
                   (unsigned long)ctx.fail_count,
                   ctx.fail_count == 1 ? "" : "s");
        printf("\n");
    }
    return ctx.fail_count > 0 ? 1 : 0;
}

/* ---- usage ------------------------------------------------------------- */

#include "../common/target_check_cli.h"

static void usage_basic(void)
{
    fprintf(stderr,
        "BoltPack v%d.%d -- lightweight portable archiver\n"
        "%s\n\n"
        "Usage: boltpack <command> [options] archive.bolt [files...]\n\n"
        "Commands:\n"
        "  create (c)   Create archive from files\n"
        "  add (a)      Add files to existing archive\n"
        "  extract (x)  Extract archive\n"
        "  list (l)     List archive contents\n"
        "  test (t)     Test archive integrity\n"
        "  info (i)     Show archive information\n"
        "  delete (d)   Delete files from archive\n",
        BP_VERSION_MAJOR, BP_VERSION_MINOR, AUTHOR_MESSAGE);
    fputs(BP_TARGET_CHECK_USAGE, stderr);
    fprintf(stderr,
        "\nCommon options:\n"
        "  -b SIZE    Block size: 8k, 16k, 32k, 64k, 256k\n"
        "  --micro                  Create a Micro archive from regular files\n"
        "  --interchange-profile-1  Mini-compatible limits for create/add\n"
        "  --target-profile=macos-modern-v1  Reject names unsafe on macOS volumes (create/add)\n"
        "  --target-profile=macos-classic-hfs-v1  Check Classic HFS names and limits (create/add)\n"
        "  --target-profile=atari-st  Check Atari ST GEMDOS names and limits (create/add)\n"
        "  --target-profile=amigaos-68k-latin1  Check AmigaOS 68k Latin-1 names and limits\n"
        "  --target-profile=sinclair-ql-latin1-v1  Check Sinclair QL names and limits\n"
        "  --target-profile=riscos-latin1-v1  Check RISC OS FileCore names and limits\n");
    fprintf(stderr,
        "  --target-profile=x68000-sjis-v1  Check X68000 Shift-JIS names and limits\n");
    fprintf(stderr,
        "  --target-auto-rename  Generate target-safe aliases and name report (create)\n"
        "  --target-name-report  Add a target name mapping report (create)\n"
        "  --help-targets       List target profiles and options\n");
    fprintf(stderr,
        "  --target-profile=dos-cp850-83  Check DOS CP850 8.3 names and limits\n"
        "  --target-profile=dos-cp437-83  Check DOS CP437 8.3 names and limits\n"
        "  --target-profile=dos16-cp850-mini  Check DOS16 mini-reader limits\n"
        "  --target-profile=win16-cp437-mini  Check Win16 mini-reader limits\n");
    fprintf(stderr,
        "  --target-profile=os2-16-cp850-mini  Check OS/2-16 mini-reader limits\n"
        "  --target-profile=os2-fat-cp850  Check OS/2 FAT 8.3 names and limits\n"
        "  --target-profile=dos-cp850-lfn-v1  Check DOS CP850 long filenames\n"
        "  --target-profile=cpm86-83  Project flat CP/M-86 uppercase 8.3 names\n");
    fprintf(stderr,
        "  --target-profile=linux-posix-v1  Check full Linux UTF-8 paths and limits\n"
        "  --target-profile=linux-mini-v1  Check Linux mini UTF-8 paths and limits\n"
        "  --target-profile=posix-utf8-v1  Check generic POSIX UTF-8 paths and limits\n"
        "  --target-profile=plan9-utf8-v1  Check Plan 9 UTF-8 paths and limits\n"
        "  --target-profile=haiku-bfs-v1  Check Haiku BFS UTF-8 paths and limits\n");
    fprintf(stderr,
        "  -0         Store only (no compression)\n"
        "  -1         BoltLite compression\n"
        "  -2         boltlz compression" BP_TAG_BOLTLZ_DEFAULT "\n"
        "  -F         Use Fluff compression" BP_TAG_FLUFF_DEFAULT "\n");
    fprintf(stderr,
        "  -l N, --level N  Exact codec level (BoltLZ: 1-2; Fluff: 1-9)\n"
        "  --light          Fast preset (BoltLZ 1; Fluff 1)\n"
        "  --standard       Default quality preset (BoltLZ 2; Fluff 8)\n"
        "  --best           Highest quality preset (BoltLZ 2; Fluff 9)\n"
        "  -o PATH    Output directory for extraction\n"
        "  -f         Force overwrite existing files\n"
        "  -n         Dry run\n"
        "  -q / -qq   Quiet / silent\n");
    fprintf(stderr,
        "\nVolumes (split an archive over several files or disks):\n"
        "  -v SIZE    Split into volumes of at most SIZE bytes (create)\n"
        "             K, M, G = x1000; Ki, Mi, Gi = x1024; e.g. 1.44M, 700M, 4G\n"
        "  --pause    Ask for new media before each volume\n"
        "  Volumes are named backup.000, backup.001, ... and the last backup.bolt.\n"
        "  To list, test or extract a set, give any of its volumes.\n");
    fprintf(stderr,
        "\nExamples:\n"
        "  boltpack create backup.bolt folder\n"
        "  boltpack extract -o out backup.bolt\n"
        "  boltpack create --fluff backup.bolt folder\n");
#ifdef BOLTPACK_NET
    bp_net_cli_usage(stderr);
#endif
    fprintf(stderr,
        "\nFor advanced compression options, run: boltpack help advanced\n");
}

static void usage_advanced(void)
{
    fprintf(stderr,
        "BoltPack v%d.%d -- advanced macOS CLI help\n"
        "%s\n\n"
        "Usage: boltpack <command> [options] archive.bolt [files...]\n\n"
        "Commands:\n"
        "  create (c)   Create archive from files\n"
        "  add (a)      Add files to existing archive\n"
        "  extract (x)  Extract archive\n"
        "  list (l)     List archive contents\n"
        "  test (t)     Test archive integrity\n"
        "  info (i)     Show archive information\n"
        "  delete (d)   Delete files from archive\n",
        BP_VERSION_MAJOR, BP_VERSION_MINOR, AUTHOR_MESSAGE);
    fputs(BP_TARGET_CHECK_USAGE, stderr);
    fprintf(stderr,
        "\nOptions:\n"
        "  -b SIZE          Block size: 8k, 16k, 32k, 64k, 256k (default: " BP_TAG_BLOCK_DEFAULT ")\n"
        "  --interchange-profile-1  Mini-compatible limits for create/add\n"
        "  --target-profile=macos-modern-v1  Reject names unsafe on macOS volumes (create/add)\n"
        "  -0, --store      Store only (no compression)\n");
    fprintf(stderr,
        "  -1, --boltlite       Use BoltLite compression\n"
        "  -2, --boltlz    Use boltlz compression" BP_TAG_BOLTLZ_DEFAULT "\n"
        "  -F, --fluff      Use Fluff compression" BP_TAG_FLUFF_DEFAULT "\n");
    fprintf(stderr,
        "  --target-auto-rename  Generate target-safe aliases and name report (create)\n"
        "  --target-name-report  Add a target name mapping report (create)\n"
        "  --help-targets       List target profiles and options\n");
    fprintf(stderr,
        "  --target-profile=macos-classic-hfs-v1  Check Classic HFS names and limits (create/add)\n"
        "  --target-profile=amigaos-68k-latin1  Check AmigaOS 68k Latin-1 names and limits\n"
        "  --target-profile=sinclair-ql-latin1-v1  Check Sinclair QL names and limits\n"
        "  --target-profile=riscos-latin1-v1  Check RISC OS FileCore names and limits\n");
    fprintf(stderr,
        "  --target-profile=x68000-sjis-v1  Check X68000 Shift-JIS names and limits\n");
    fprintf(stderr,
        "  --target-profile=dos-cp850-83  Check DOS CP850 8.3 names and limits\n"
        "  --target-profile=dos-cp437-83  Check DOS CP437 8.3 names and limits\n"
        "  --target-profile=dos16-cp850-mini  Check DOS16 mini-reader limits\n"
        "  --target-profile=win16-cp437-mini  Check Win16 mini-reader limits\n");
    fprintf(stderr,
        "  --target-profile=os2-16-cp850-mini  Check OS/2-16 mini-reader limits\n"
        "  --target-profile=os2-fat-cp850  Check OS/2 FAT 8.3 names and limits\n"
        "  --target-profile=dos-cp850-lfn-v1  Check DOS CP850 long filenames\n"
        "  --target-profile=cpm86-83  Project flat CP/M-86 uppercase 8.3 names\n");
    fprintf(stderr,
        "  --target-profile=linux-posix-v1  Check full Linux UTF-8 paths and limits\n"
        "  --target-profile=linux-mini-v1  Check Linux mini UTF-8 paths and limits\n"
        "  --target-profile=posix-utf8-v1  Check generic POSIX UTF-8 paths and limits\n"
        "  --target-profile=plan9-utf8-v1  Check Plan 9 UTF-8 paths and limits\n"
        "  --target-profile=haiku-bfs-v1  Check Haiku BFS UTF-8 paths and limits\n");
    fprintf(stderr,
        "  -l N, --level N  Exact codec level (BoltLZ: 1-2; Fluff: 1-9)\n"
        "  --light          Fast preset (BoltLZ 1; Fluff 1)\n"
        "  --standard       Default quality preset (BoltLZ 2; Fluff 8)\n"
        "  --best           Highest quality preset (BoltLZ 2; Fluff 9)\n"
        "  --block-size N   Long-form alias for -b\n"
        "  --output PATH    Long-form alias for -o\n");
    fprintf(stderr,
        "  --force          Long-form alias for -f\n"
        "  --dry-run        Long-form alias for -n\n"
        "  --quiet          Long-form alias for -q\n"
        "  --silent         Long-form alias for -qq\n");
#ifdef BOLTPACK_ENCRYPTION
    usage_encryption();
#endif
}

static void usage_targets(void)
{
    usage_basic();
    fputs("\nMicro transfer profiles:\n" BP_MICRO_TARGET_HELP, stderr);
    fprintf(stderr,
            "\nUse --target-profile=PROFILE on create or add. Auto-rename is create-only\n"
            "and generates a name report; macos-modern-v1 does not yet support it.\n"
            "The profile is not stored in the archive; select it again when adding.\n");
}

static void usage(void)
{
    usage_basic();
}

/* ---- main -------------------------------------------------------------- */

#ifdef BOLTPACK_ENCRYPTION
static int cli_main(int argc, char **argv);

int main(int argc, char **argv)
{
    int r = cli_main(argc, argv);
    enc_forget_secret();
    return (r != 0 && g_enc_exit != 0) ? g_enc_exit : r;
}

static int cli_main(int argc, char **argv)
#else
int main(int argc, char **argv)
#endif
{
    char command;
    bp_uint32 block_size = 0;
    bp_uint8  method     = BP_DEFAULT_METHOD;
    const char *debug_env = getenv("BOLTPACK_DEBUG");
    int opt_level = 0;
    const char *out_dir  = NULL;
    int force   = 0;
    int dry_run = 0;
    int interchange_profile = 0;
    int macos_target_profile = 0;
    int classic_hfs_profile = 0;
    int amiga_profile = 0;
    int cpm86_profile = 0;
    int atari_profile = 0;
    int ql_profile = 0;
    int riscos_profile = 0;
    int x68000_profile = 0;
    int target_profile_seen = 0;
    int dos_profile = MAC_DOS_PROFILE_NONE;
    target_profile_t utf8_profile = TARGET_PROFILE_NONE;
    target_profile_t auto_profile = TARGET_PROFILE_NONE;
    int target_auto_rename = 0;
    int target_name_report = 0;
    int codec_given = 0;
    int i;
#ifdef BOLTPACK_ENCRYPTION
    int enc_opt;
#endif

    if (argc < 2) { usage(); return 1; }

    if (debug_env != NULL && debug_env[0] != '\0' && debug_env[0] != '0')
        g_nattr_debug = 1;

    if (strcmp(argv[1], "help") == 0 ||
        strcmp(argv[1], "--help") == 0 ||
        strcmp(argv[1], "-h") == 0) {
        if (argc >= 3 &&
            (strcmp(argv[2], "targets") == 0 || strcmp(argv[2], "--help-targets") == 0)) {
            usage_targets();
        } else if (argc >= 3 &&
            (strcmp(argv[2], "advanced") == 0 ||
             strcmp(argv[2], "--advanced") == 0 ||
             strcmp(argv[2], "--help-advanced") == 0)) {
            usage_advanced();
        } else {
            usage_basic();
        }
        return 0;
    }

    if (strcmp(argv[1], "--help-advanced") == 0) {
        usage_advanced();
        return 0;
    }
    if (strcmp(argv[1], "--help-targets") == 0) {
        usage_targets();
        return 0;
    }

    if (strcmp(argv[1], "check-target") == 0)
        return bp_target_check_cli(argc, argv);

    command = parse_command_name(argv[1]);
    if (command == '\0') {
        fprintf(stderr, "boltpack: unknown command: %s\n", argv[1]);
        usage(); return 1;
    }
    {
        int needs_arg = 1;
#ifdef BOLTPACK_NET
        if (command == 'L' || command == 'S') needs_arg = 0;
#endif
        if (needs_arg && argc < 3) { usage(); return 1; }
    }

    i = 2;
    while (i < argc && argv[i][0] == '-') {
        if (strncmp(argv[i], "--target-profile=", 17) == 0) {
            if (target_profile_seen++) {
                fprintf(stderr, "boltpack: select only one target profile\n");
                return 1;
            }
            auto_profile = bp_target_profile_from_name(argv[i] + 17);
        }
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage_basic();
            return 0;
        } else if (strcmp(argv[i], "--help-advanced") == 0) {
            usage_advanced();
            return 0;
        } else if (strcmp(argv[i], "--help-targets") == 0) {
            usage_targets();
            return 0;
        } else if (strcmp(argv[i], "--micro") == 0) {
            g_create_micro = 1; i++;
        } else if (strcmp(argv[i], "--interchange-profile-1") == 0) {
            interchange_profile = 1;
            i++;
        } else if (strncmp(argv[i], "--target-profile=", 17) == 0 &&
                   bp_micro_target_block_size(auto_profile)) {
            g_create_micro = 1;
            g_micro_profile = auto_profile;
            i++;
        } else if (strcmp(argv[i], "--target-profile=atari-st") == 0) {
            if (macos_target_profile || classic_hfs_profile || amiga_profile ||
                cpm86_profile || ql_profile || riscos_profile ||
                dos_profile != MAC_DOS_PROFILE_NONE ||
                atari_profile) {
                fprintf(stderr, "boltpack: select only one target profile\n");
                return 1;
            }
            atari_profile = 1;
            i++;
        } else if (strcmp(argv[i], "--target-profile=macos-modern-v1") == 0) {
            if (classic_hfs_profile || amiga_profile || cpm86_profile ||
                ql_profile || riscos_profile || atari_profile ||
                dos_profile != MAC_DOS_PROFILE_NONE) {
                fprintf(stderr, "boltpack: select only one target profile\n");
                return 1;
            }
            macos_target_profile = 1;
            i++;
        } else if (strcmp(argv[i], "--target-profile=macos-classic-hfs-v1") == 0) {
            if (macos_target_profile || amiga_profile || cpm86_profile ||
                ql_profile || riscos_profile || atari_profile ||
                dos_profile != MAC_DOS_PROFILE_NONE) {
                fprintf(stderr, "boltpack: select only one target profile\n");
                return 1;
            }
            classic_hfs_profile = 1;
            i++;
        } else if (strcmp(argv[i],
                          "--target-profile=amigaos-68k-latin1") == 0) {
            if (macos_target_profile || classic_hfs_profile || cpm86_profile ||
                ql_profile || riscos_profile || atari_profile ||
                dos_profile != MAC_DOS_PROFILE_NONE) {
                fprintf(stderr, "boltpack: select only one target profile\n");
                return 1;
            }
            amiga_profile = 1;
            i++;
        } else if (strcmp(argv[i],
                          "--target-profile=sinclair-ql-latin1-v1") == 0) {
            if (macos_target_profile || classic_hfs_profile || amiga_profile ||
                cpm86_profile || atari_profile || riscos_profile ||
                dos_profile != MAC_DOS_PROFILE_NONE || ql_profile) {
                fprintf(stderr, "boltpack: select only one target profile\n");
                return 1;
            }
            ql_profile = 1;
            i++;
        } else if (strcmp(argv[i],
                          "--target-profile=riscos-latin1-v1") == 0) {
            if (macos_target_profile || classic_hfs_profile || amiga_profile ||
                cpm86_profile || atari_profile || ql_profile ||
                dos_profile != MAC_DOS_PROFILE_NONE || riscos_profile) {
                fprintf(stderr, "boltpack: select only one target profile\n");
                return 1;
            }
            riscos_profile = 1;
            i++;
        } else if (strcmp(argv[i], "--target-profile=x68000-sjis-v1") == 0) {
            x68000_profile = 1;
            i++;
        } else if (strcmp(argv[i], "--target-profile=linux-posix-v1") == 0 ||
                   strcmp(argv[i], "--target-profile=posix-utf8-v1") == 0 ||
                   strcmp(argv[i], "--target-profile=plan9-utf8-v1") == 0 ||
                   strcmp(argv[i], "--target-profile=linux-mini-v1") == 0 ||
                   strcmp(argv[i], "--target-profile=haiku-bfs-v1") == 0) {
            if (macos_target_profile || classic_hfs_profile || amiga_profile ||
                cpm86_profile || ql_profile || riscos_profile ||
                atari_profile || x68000_profile ||
                dos_profile != MAC_DOS_PROFILE_NONE) {
                fprintf(stderr, "boltpack: select only one target profile\n");
                return 1;
            }
            utf8_profile = bp_target_profile_from_name(argv[i] + 17);
            i++;
        } else if (strcmp(argv[i], "--target-profile=cpm86-83") == 0) {
            if (macos_target_profile || classic_hfs_profile || amiga_profile ||
                ql_profile || riscos_profile || atari_profile ||
                cpm86_profile ||
                dos_profile != MAC_DOS_PROFILE_NONE) {
                fprintf(stderr, "boltpack: select only one target profile\n");
                return 1;
            }
            cpm86_profile = 1;
            i++;
        } else if (strncmp(argv[i], "--target-profile=", 17) == 0 &&
                   (strcmp(argv[i] + 17, "dos-cp850-83") == 0 ||
                    strcmp(argv[i] + 17, "dos-cp437-83") == 0 ||
                    strcmp(argv[i] + 17, "dos16-cp850-mini") == 0 ||
                    strcmp(argv[i] + 17, "win16-cp437-mini") == 0 ||
                    strcmp(argv[i] + 17, "os2-16-cp850-mini") == 0 ||
                    strcmp(argv[i] + 17, "os2-fat-cp850") == 0 ||
                    strcmp(argv[i] + 17, "dos-cp850-lfn-v1") == 0)) {
            if (macos_target_profile || classic_hfs_profile || amiga_profile ||
                ql_profile || riscos_profile || atari_profile ||
                dos_profile != MAC_DOS_PROFILE_NONE) {
                fprintf(stderr, "boltpack: select only one target profile\n");
                return 1;
            }
            if (strcmp(argv[i] + 17, "dos-cp850-83") == 0)
                dos_profile = MAC_DOS_PROFILE_CP850_83;
            else if (strcmp(argv[i] + 17, "dos-cp437-83") == 0)
                dos_profile = MAC_DOS_PROFILE_CP437_83;
            else if (strcmp(argv[i] + 17, "dos16-cp850-mini") == 0)
                dos_profile = MAC_DOS_PROFILE_DOS16_CP850;
            else if (strcmp(argv[i] + 17, "win16-cp437-mini") == 0)
                dos_profile = MAC_DOS_PROFILE_WIN16_CP437;
            else if (strcmp(argv[i] + 17, "os2-16-cp850-mini") == 0)
                dos_profile = MAC_DOS_PROFILE_OS2_16_CP850;
            else if (strcmp(argv[i] + 17, "dos-cp850-lfn-v1") == 0)
                dos_profile = MAC_DOS_PROFILE_CP850_LFN;
            else
                dos_profile = MAC_DOS_PROFILE_OS2_FAT_CP850;
            i++;
        } else if (strncmp(argv[i], "--target-profile=", 17) == 0) {
            fprintf(stderr, "boltpack: unknown target profile: %s\n",
                    argv[i] + 17);
            return 1;
        } else if (strcmp(argv[i], "--target-auto-rename") == 0) {
            target_auto_rename = 1;
            i++;
        } else if (strcmp(argv[i], "--target-name-report") == 0) {
            target_name_report = 1;
            i++;
        } else if (strcmp(argv[i], "-b") == 0 ||
                   strcmp(argv[i], "--block-size") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "boltpack: %s requires an argument\n", argv[i]);
                return 1;
            }
            block_size = parse_block_size(argv[i + 1]);
            if (block_size == 0) {
                fprintf(stderr, "boltpack: invalid block size: %s\n",
                        argv[i + 1]);
                return 1;
            }
            i += 2;
        } else if (strcmp(argv[i], "-0") == 0 ||
                   strcmp(argv[i], "--store") == 0) {
            method = BP_METHOD_STORED; codec_given = 1; i++;
        } else if (strcmp(argv[i], "-1") == 0 ||
                   strcmp(argv[i], "--boltlite") == 0) {
            method = BP_METHOD_BOLTLITE; codec_given = 1; i++;
        } else if (strcmp(argv[i], "-2") == 0 ||
                   strcmp(argv[i], "--boltlz") == 0) {
            method = BP_METHOD_BOLTLZ; codec_given = 1; i++;
        } else if (strcmp(argv[i], "-F") == 0 ||
                   strcmp(argv[i], "--fluff") == 0) {
            method = BP_METHOD_FLUFF; codec_given = 1; i++;
        } else if (strcmp(argv[i], "-l") == 0 ||
                   strcmp(argv[i], "--level") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "boltpack: %s requires an argument\n", argv[i]);
                return 1;
            }
            opt_level = atoi(argv[i + 1]);
            if (opt_level < 1 || opt_level > 9) {
                fprintf(stderr, "boltpack: -l level must be 1-9\n");
                return 1;
            }
            i += 2;
        } else if (strcmp(argv[i], "--light") == 0) {
            opt_level = -1;
            i++;
        } else if (strcmp(argv[i], "--standard") == 0) {
            opt_level = -2;
            i++;
        } else if (strcmp(argv[i], "--best") == 0) {
            opt_level = -3;
            i++;
        } else if (strcmp(argv[i], "-qq") == 0 ||
                   strcmp(argv[i], "--silent") == 0) {
            g_verbosity = VERB_SILENT; i++;
        } else if (strcmp(argv[i], "-q") == 0 ||
                   strcmp(argv[i], "--quiet") == 0) {
            g_verbosity = VERB_QUIET; i++;
        } else if (strcmp(argv[i], "-o") == 0 ||
                   strcmp(argv[i], "--output") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "boltpack: %s requires an argument\n", argv[i]);
                return 1;
            }
            out_dir = argv[i + 1]; i += 2;
        } else if (strcmp(argv[i], "-f") == 0 ||
                   strcmp(argv[i], "--force") == 0) {
            force = 1; i++;
        } else if (strcmp(argv[i], "-n") == 0 ||
                   strcmp(argv[i], "--dry-run") == 0) {
            dry_run = 1; i++;
        } else if (strcmp(argv[i], "-v") == 0 ||
                   strcmp(argv[i], "--volume-size") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "boltpack: %s requires a size, such as 1.44M or 700M\n",
                        argv[i]);
                return 1;
            }
            if (bp_parse_volume_size(argv[i + 1], &g_volume_size) != 0) {
                fprintf(stderr,
                        "boltpack: invalid volume size: %s (examples: 1.44M, 720K, 700M, 4G, 1474560)\n",
                        argv[i + 1]);
                return 1;
            }
            if (bp_u64_cmp(g_volume_size, bp_u64_from_u32(BP_VOLUME_SIZE_MIN)) < 0) {
                fprintf(stderr, "boltpack: volume size %s is below the 16K minimum\n",
                        argv[i + 1]);
                return 1;
            }
            g_volume_mode = 1;
            g_volume_size_text = argv[i + 1];
            i += 2;
        } else if (strcmp(argv[i], "--pause") == 0) {
            g_pause = 1;
            i++;
#ifdef BOLTPACK_ENCRYPTION
        } else if ((enc_opt = enc_cli_take_option(&i, argc, argv)) != 0) {
            if (enc_opt < 0) return 1;
#endif
#ifdef BOLTPACK_NET
        } else if (bp_net_cli_take_option(&i, argc, argv)) {
            /* consumed a network option */
#endif
        } else {
            { char lab[64]; fprintf(stderr, "boltpack: unknown option: %s\n", cli_option_label(argv[i], lab, sizeof lab)); }
            usage(); return 1;
        }
    }

    {
        int incompatible = command != 'c' || interchange_profile || g_volume_mode || g_pause ||
                           (target_profile_seen && g_micro_profile == TARGET_PROFILE_NONE) ||
                           target_auto_rename || target_name_report
#ifdef BOLTPACK_ENCRYPTION
                           || g_enc_encrypt
#endif
            ;
        const char *error = bp_micro_target_options(g_micro_profile, g_create_micro,
                                                   incompatible, &block_size, codec_given,
                                                   &method, &opt_level);
        if (error != NULL) {
            fprintf(stderr, "boltpack: %s\n", error);
            return 1;
        }
    }

#ifdef BOLTPACK_ENCRYPTION
    if (enc_cli_prepare_create(command, interchange_profile,
                               macos_target_profile || classic_hfs_profile || amiga_profile || cpm86_profile ||
                               atari_profile || ql_profile || riscos_profile || x68000_profile ||
                               dos_profile != MAC_DOS_PROFILE_NONE || utf8_profile != TARGET_PROFILE_NONE ||
                               auto_profile != TARGET_PROFILE_NONE,
                               &method, &block_size, codec_given))
        return 1;
    g_enc_codec_given = codec_given;
    g_enc_user_block = block_size;
#endif

    if (opt_level < 0) {
        if (method == BP_METHOD_BOLTLZ)
            opt_level = (opt_level == -1) ? 1 : 2;
        else if (method == BP_METHOD_FLUFF)
            opt_level = (opt_level == -1) ? 1 : (opt_level == -2 ? 8 : 9);
    }
    if (opt_level < 0) {
        fprintf(stderr,
                "boltpack: quality presets are only supported for BoltLZ and Fluff\n");
        return 1;
    }
    if (!g_create_micro && opt_level > 0) {
        if (method == BP_METHOD_BOLTLZ && opt_level > 2) {
            fprintf(stderr, "boltpack: BoltLZ level must be 1-2\n");
            return 1;
        }
        if (method != BP_METHOD_BOLTLZ && method != BP_METHOD_FLUFF) {
            fprintf(stderr,
                    "boltpack: -l is only supported for BoltLZ and Fluff\n");
            return 1;
        }
    }
    g_target_atari = atari_profile;
    if (atari_profile) {
        if ((command != 'c' && command != 'a') ||
            (block_size != 0 && block_size != BP_BLOCK_16K) ||
            (codec_given && method != BP_METHOD_BOLTLITE &&
             method != BP_METHOD_STORED) || opt_level != 0) {
            fprintf(stderr,
                    "boltpack: atari-st requires create/add, Stored or BoltLite, 16 KiB blocks, and no codec level\n");
            return 1;
        }
        interchange_profile = 1;
        block_size = BP_BLOCK_16K;
        if (!codec_given || method != BP_METHOD_STORED)
            method = BP_METHOD_BOLTLITE;
    }
    if (ql_profile) {
        if ((command != 'c' && command != 'a') ||
            (block_size != 0 && block_size != BP_BLOCK_16K) ||
            (codec_given && method != BP_METHOD_BOLTLITE &&
             method != BP_METHOD_STORED) || opt_level != 0) {
            fprintf(stderr,
                    "boltpack: sinclair-ql-latin1-v1 requires create/add, Stored or BoltLite, 16 KiB blocks, and no codec level\n");
            return 1;
        }
        interchange_profile = 1;
        block_size = BP_BLOCK_16K;
        if (!codec_given || method != BP_METHOD_STORED)
            method = BP_METHOD_BOLTLITE;
    }
    if (riscos_profile) {
        if ((command != 'c' && command != 'a') ||
            (block_size != 0 && block_size != BP_BLOCK_16K) ||
            (codec_given && method != BP_METHOD_BOLTLITE &&
             method != BP_METHOD_STORED) || opt_level != 0) {
            fprintf(stderr,
                    "boltpack: riscos-latin1-v1 requires create/add, Stored or BoltLite, 16 KiB blocks, and no codec level\n");
            return 1;
        }
        interchange_profile = 1;
        block_size = BP_BLOCK_16K;
        if (!codec_given || method != BP_METHOD_STORED)
            method = BP_METHOD_BOLTLITE;
    }
    if (x68000_profile) {
        if ((command != 'c' && command != 'a') ||
            (block_size != 0 && block_size != BP_BLOCK_16K) ||
            (codec_given && method != BP_METHOD_BOLTLITE && method != BP_METHOD_STORED) ||
            opt_level != 0) {
            fprintf(stderr, "boltpack: x68000-sjis-v1 requires create/add, Stored or BoltLite, 16 KiB blocks, and no codec level\n");
            return 1;
        }
        interchange_profile = 1;
        block_size = BP_BLOCK_16K;
        if (!codec_given || method != BP_METHOD_STORED) method = BP_METHOD_BOLTLITE;
    }
    if (utf8_profile == TARGET_PROFILE_HAIKU_BFS) {
        if ((command != 'c' && command != 'a') ||
            (block_size != 0 && block_size != BP_BLOCK_16K) ||
            (codec_given && method != BP_METHOD_BOLTLITE &&
             method != BP_METHOD_STORED) || opt_level != 0) {
            fprintf(stderr,
                    "boltpack: haiku-bfs-v1 requires create/add, Stored or BoltLite, 16 KiB blocks, and no codec level\n");
            return 1;
        }
        interchange_profile = 1;
        block_size = BP_BLOCK_16K;
        if (!codec_given || method != BP_METHOD_STORED)
            method = BP_METHOD_BOLTLITE;
    }
    if (utf8_profile == TARGET_PROFILE_LINUX_MINI && !codec_given)
        method = BP_METHOD_BOLTLZ; /* mini profile excludes Fluff */
    if (utf8_profile == TARGET_PROFILE_LINUX_MINI &&
        ((command != 'c' && command != 'a') ||
         (block_size != 0 && block_size > BP_BLOCK_32K) ||
         method > BP_METHOD_BOLTLZ)) {
        fprintf(stderr,
                "boltpack: linux-mini-v1 requires create/add, Stored, BoltLite, or BoltLZ, and blocks no larger than 32 KiB\n");
        return 1;
    }
    if (utf8_profile != TARGET_PROFILE_NONE &&
        command != 'c' && command != 'a') {
        fprintf(stderr,
                "boltpack: the selected UTF-8 target profile requires create/add\n");
        return 1;
    }
    if (interchange_profile) {
        if ((command != 'c' && command != 'a') ||
            block_size > BP_BLOCK_32K ||
            (codec_given && method != BP_METHOD_BOLTLITE &&
             method != BP_METHOD_STORED) || opt_level != 0) {
            fprintf(stderr,
                    "boltpack: Interchange Profile 1 requires create/add, BoltLite or Stored, 16 KiB blocks, and no codec level\n");
            return 1;
        }
        block_size = BP_BLOCK_16K;
        if (!codec_given || method != BP_METHOD_STORED)
            method = BP_METHOD_BOLTLITE;
    }
    if (amiga_profile) {
        if ((command != 'c' && command != 'a') ||
            (block_size != 0 && block_size != BP_BLOCK_16K) ||
            (codec_given && method != BP_METHOD_BOLTLITE &&
             method != BP_METHOD_STORED) || opt_level != 0) {
            fprintf(stderr,
                    "boltpack: amigaos-68k-latin1 requires create/add, Stored or BoltLite, 16 KiB blocks, and no codec level\n");
            return 1;
        }
        interchange_profile = 1;
        block_size = BP_BLOCK_16K;
        if (!codec_given || method != BP_METHOD_STORED)
            method = BP_METHOD_BOLTLITE;
    }
    if (classic_hfs_profile) {
        if ((command != 'c' && command != 'a') ||
            (block_size != 0 && block_size != BP_BLOCK_16K) ||
            (codec_given && method != BP_METHOD_BOLTLITE &&
             method != BP_METHOD_STORED) || opt_level != 0) {
            fprintf(stderr,
                    "boltpack: macos-classic-hfs-v1 requires create/add, Stored or BoltLite, 16 KiB blocks, and no codec level\n");
            return 1;
        }
        interchange_profile = 1;
        block_size = BP_BLOCK_16K;
        if (!codec_given || method != BP_METHOD_STORED)
            method = BP_METHOD_BOLTLITE;
    }
    if (dos_profile != MAC_DOS_PROFILE_NONE) {
        if ((command != 'c' && command != 'a') ||
            (block_size != 0 && block_size != BP_BLOCK_16K) ||
            (codec_given && method != BP_METHOD_BOLTLITE &&
             method != BP_METHOD_STORED) || opt_level != 0) {
            fprintf(stderr,
                    "boltpack: %s requires create/add, Stored or BoltLite, 16 KiB blocks, and no codec level\n",
                    mac_dos_profile_name(dos_profile));
            return 1;
        }
        interchange_profile = 1;
        block_size = BP_BLOCK_16K;
        if (!codec_given || method != BP_METHOD_STORED)
            method = BP_METHOD_BOLTLITE;
    }
    if (cpm86_profile) {
        if ((command != 'c' && command != 'a') ||
            block_size > BP_BLOCK_32K ||
            (codec_given && method != BP_METHOD_BOLTLITE &&
             method != BP_METHOD_STORED) || opt_level != 0) {
            fprintf(stderr,
                    "boltpack: cpm86-83 requires create/add, Stored or BoltLite, blocks no larger than 32 KiB, and no codec level\n");
            return 1;
        }
        if (block_size == 0) block_size = BP_BLOCK_32K;
        if (!codec_given || method != BP_METHOD_STORED)
            method = BP_METHOD_BOLTLITE;
    }
    if (macos_target_profile && command != 'c' && command != 'a') {
        fprintf(stderr,
                "boltpack: macos-modern-v1 target profile requires create/add\n");
        return 1;
    }
    if (atari_profile && command != 'c' && command != 'a') {
        fprintf(stderr,
                "boltpack: atari-st target profile requires create/add\n");
        return 1;
    }
    if (classic_hfs_profile && command != 'c' && command != 'a') {
        fprintf(stderr,
                "boltpack: macos-classic-hfs-v1 target profile requires create/add\n");
        return 1;
    }
    if (amiga_profile && command != 'c' && command != 'a') {
        fprintf(stderr,
                "boltpack: amigaos-68k-latin1 target profile requires create/add\n");
        return 1;
    }
    if (dos_profile != MAC_DOS_PROFILE_NONE &&
        command != 'c' && command != 'a') {
        fprintf(stderr,
                "boltpack: %s target profile requires create/add\n",
                mac_dos_profile_name(dos_profile));
        return 1;
    }
    if (cpm86_profile && command != 'c' && command != 'a') {
        fprintf(stderr, "boltpack: cpm86-83 target profile requires create/add\n");
        return 1;
    }
    if (target_auto_rename && (command != 'c' || auto_profile == TARGET_PROFILE_NONE)) {
        fprintf(stderr, "boltpack: --target-auto-rename requires create and a supported --target-profile\n");
        return 1;
    }
    if (target_name_report &&
        (command != 'c' || auto_profile == TARGET_PROFILE_NONE ||
         (!target_auto_rename && auto_profile != TARGET_PROFILE_ATARI_ST))) {
        fprintf(stderr, "boltpack: --target-name-report requires Atari create or --target-auto-rename\n");
        return 1;
    }
    if (target_auto_rename) g_mac_auto_profile = auto_profile;
    if (target_auto_rename || target_name_report) g_mac_report_profile = auto_profile;
    if (g_volume_mode && command != 'c') {
        fprintf(stderr,
                "boltpack: -v applies to create; to read a volume set, name any of its volumes\n");
        return 1;
    }
    if (g_pause && command != 'c' && command != 'l' && command != 'x' &&
        command != 't' && command != 'i') {
        fprintf(stderr, "boltpack: --pause applies to create, list, extract, test and info\n");
        return 1;
    }
    if (g_pause && command == 'c' && !g_volume_mode) {
        fprintf(stderr, "boltpack: --pause with create needs -v SIZE\n");
        return 1;
    }
    if (g_volume_mode && (interchange_profile || cpm86_profile) &&
        (g_volume_size.hi != 0 || g_volume_size.lo > 2147483647UL)) {
        fprintf(stderr,
                "boltpack: this profile limits each volume to 2 GiB; choose a smaller -v\n");
        return 1;
    }
    if (command == 'x' && i + 1 < argc) {
        fprintf(stderr,
                "boltpack: extract options must precede the archive name\n");
        return 1;
    }

    if (method == BP_METHOD_FLUFF && block_size == 0) {
        block_size = BP_BLOCK_256K;
    }

    g_target_classic_hfs = classic_hfs_profile;
    g_target_amiga_68k = amiga_profile;
    g_target_dos_family = dos_profile != MAC_DOS_PROFILE_NONE;
    g_target_cpm86 = cpm86_profile;
    g_target_ql = ql_profile;
    g_target_riscos = riscos_profile;
    g_target_x68000 = x68000_profile;
    g_mac_utf8_profile = utf8_profile;
    g_target_dos_profile_label = g_target_dos_family
                               ? mac_dos_profile_name(dos_profile) : NULL;

    switch (command) {
    case 'c': return cmd_create(argc - i, argv + i, block_size, method,
                                opt_level, interchange_profile,
                                macos_target_profile, classic_hfs_profile,
                                amiga_profile, dos_profile);
    case 'a': return cmd_add(argc - i, argv + i, block_size, method,
                             opt_level, interchange_profile,
                             macos_target_profile, classic_hfs_profile,
                             amiga_profile, dos_profile);
    case 'l':
        if (i >= argc) {
            fprintf(stderr, "boltpack: list requires archive name\n");
            return 1;
        }
        return cmd_list(argv[i]);
    case 'x':
        if (i >= argc) {
            fprintf(stderr, "boltpack: extract requires archive name\n");
            return 1;
        }
        return cmd_extract(argv[i], out_dir, force, dry_run);
    case 't':
        if (i >= argc) {
            fprintf(stderr, "boltpack: test requires archive name\n");
            return 1;
        }
        return cmd_test(argv[i]);
    case 'i':
        if (i >= argc) {
            fprintf(stderr, "boltpack: info requires archive name\n");
            return 1;
        }
        return cmd_info(argv[i]);
    case 'd': return cmd_delete(argc - i, argv + i);
    case 'K':
#ifdef BOLTPACK_ENCRYPTION
        if (i >= argc) {
            fprintf(stderr, "boltpack: keygen requires the name of the key file to write\n");
            return 1;
        }
        return cmd_keygen(argv[i], force);
#else
        fprintf(stderr, "boltpack: encryption support not compiled in (rebuild with ENABLE_ENCRYPTION=1)\n");
        return 1;
#endif
#ifdef BOLTPACK_NET
    case 'L': return cmd_listen(out_dir, force);
    case 'S': return cmd_scan();
#endif
    default:
        fprintf(stderr, "boltpack: unknown command: %c\n", command);
        usage(); return 1;
    }
}
