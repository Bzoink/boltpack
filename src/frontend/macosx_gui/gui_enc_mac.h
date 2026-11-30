/*
 * gui_enc_mac.h -- encrypted archives (format 8, experimental) for the macOS Cocoa GUI.  Plain C, no Cocoa: main.m includes it
 * only in a modern build with BOLTPACK_ENCRYPTION (not the legacy 10.5 GUI), and it is compiled and tested on any POSIX host by
 * test/macosx_gui_enc_tool.c.  The Cocoa side (dialogs, menus) is in main.m.
 *
 *  - Reading: the wrappers below take the place of bp_archive_info / list / test_progress / extract_all_ex.  A plain (format 7)
 *    archive takes the old call.  A format 8 archive uses the secret in g_bpm_sec; without one (or a wrong one) the call returns
 *    BP_ERR_PASSWORD and the Cocoa side asks the user and calls again.
 *  - Writing: bpm_open_writer / the bp_archive_add_entry_ex redirect / bpm_finalize make an encrypted archive instead of a plain
 *    one (stored, BoltLite, BoltLZ or Fluff; no compatibility profile; no byte-level progress, so the progress panel moves per file).
 *  - The password is typed text: UTF-8, then bp_password_bytes with BP_PW_FROM_PROMPT, exactly as the command line treats a typed
 *    password, so an archive made here opens on the command line with the same password and the other way round.
 *
 * Never built or run on a Mac by the author of this file; the host test covers this header, not main.m.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Released under the BSD 2-Clause License
 */

#ifndef GUI_ENC_MAC_H
#define GUI_ENC_MAC_H

#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

#include "archive_any.h"
#include "crypto/bp_password.h"
#include "crypto/bp_entropy.h"

typedef struct {
    bp_uint8   bytes[BP_PASSWORD_MAX];
    bp_uint32  len;
    int        have;
    int        kind;            /* 0 a password, 1 a key file */
    char       path[4096];      /* the archive this secret was typed or made for ("" if none) */
} bpm_secret_t;

static bpm_secret_t g_bpm_sec;

static void bpm_secret_wipe(void)
{
    bp_wipe(&g_bpm_sec, (bp_uint32)sizeof g_bpm_sec);
    bp_enc_forget_keys();
}

/* Put the secret of the archive on screen aside before a Create asks for (and so replaces) the secret of a new archive, and bring it
 * back if the Create does not end in opening the new archive.  bpm_secret_back always wipes the copy. */
static void bpm_secret_aside(bpm_secret_t *keep)
{
    *keep = g_bpm_sec;
}

static void bpm_secret_back(bpm_secret_t *keep, int restore)
{
    if (restore) g_bpm_sec = *keep;
    bp_wipe(keep, (bp_uint32)sizeof *keep);
}

/* Keep the secret only if it belongs to this archive (a freshly made one), else drop it. */
static void bpm_secret_keep_only_for(const char *path)
{
    if (!g_bpm_sec.have || strcmp(g_bpm_sec.path, path) != 0) bpm_secret_wipe();
}

static void bpm_secret_set_path(const char *path)
{
    if (g_bpm_sec.have && strlen(path) < sizeof g_bpm_sec.path) strcpy(g_bpm_sec.path, path);
}

/* The format version of the archive in a stream and, for format 8, the key header's kdf (0: a key file, 1: a password).
 * 0 if it cannot be told. */
static int bpm_peek(bp_io_t *io, int *kdf)
{
    bp_uint8 h[38];
    *kdf = 0;
    if (io->seek == NULL || io->read == NULL || io->seek(io->handle, 0, 0) != 0 || io->read(io->handle, h, 6) != 6) return 0;
    if (h[0] != BP_MAGIC_0 || h[1] != BP_MAGIC_1 || h[2] != BP_MAGIC_2 || h[3] != BP_MAGIC_3) return 0;
    if (bp_read_le16(h + 4) == 8) {
        if (io->seek(io->handle, 0, 0) != 0 || io->read(io->handle, h, 38) != 38) return 0;
        *kdf = h[37];
        return 8;
    }
    return (int)bp_read_le16(h + 4);
}

/* ---- the secret ------------------------------------------------------------------------------------------------------ */

/* A typed password (UTF-8 text) as the password bytes the format uses.  0, or -1 when it cannot be used (empty, longer than 1,024
 * bytes, not valid text). */
static int bpm_set_password(const char *utf8)
{
    bp_uint32 olen = 0;
    bp_uint8 out[BP_PASSWORD_MAX];
    size_t n = strlen(utf8);
    bpm_secret_wipe();
    if (n == 0 || n > BP_PASSWORD_MAX * 4U) return -1;
    if (bp_password_bytes((const bp_uint8 *)utf8, (bp_uint32)n, BP_PW_FROM_PROMPT, out, &olen) != BP_PW_OK) return -1;
    memcpy(g_bpm_sec.bytes, out, olen);
    bp_wipe(out, (bp_uint32)sizeof out);
    g_bpm_sec.len = olen;
    g_bpm_sec.have = 1;
    g_bpm_sec.kind = 0;
    return 0;
}

static int bpm_hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* A key file holds the 32 key bytes, or 64 hexadecimal digits and an optional line ending.  0 or -1. */
static int bpm_load_key_file(const char *path)
{
    unsigned char raw[512];
    size_t n, i;
    FILE *f;
    int ok = 0;
    bpm_secret_wipe();
    if (path == NULL || path[0] == '\0') return -1;
    f = fopen(path, "rb");
    if (f == NULL) return -1;
    n = fread(raw, 1, sizeof raw, f);
    fclose(f);
    if (n == 32) {
        memcpy(g_bpm_sec.bytes, raw, 32);
        ok = 1;
    } else {
        while (n > 0 && (raw[n - 1] == '\n' || raw[n - 1] == '\r' || raw[n - 1] == ' ' || raw[n - 1] == '\t')) n--;
        if (n == 64) {
            ok = 1;
            for (i = 0; i < 32; i++) {
                int h = bpm_hexval(raw[2 * i]), l = bpm_hexval(raw[2 * i + 1]);
                if (h < 0 || l < 0) { ok = 0; break; }
                g_bpm_sec.bytes[i] = (bp_uint8)((h << 4) | l);
            }
        }
    }
    bp_wipe(raw, (bp_uint32)sizeof raw);
    if (!ok) { bp_wipe(g_bpm_sec.bytes, 32); return -1; }
    g_bpm_sec.len = 32;
    g_bpm_sec.have = 1;
    g_bpm_sec.kind = 1;
    return 0;
}

/* Write a new random 256-bit key as 64 hexadecimal digits and a line ending, mode 0600; an existing file is never replaced. */
static int bpm_make_key_file(const char *path)
{
    bp_uint8 key[32];
    char text[65];
    const char *hex = "0123456789abcdef";
    int fd, i, ok;
    if (bp_random_secret(key, 32) != BP_CRYPTO_OK) return -1;
    for (i = 0; i < 32; i++) { text[2 * i] = hex[key[i] >> 4]; text[2 * i + 1] = hex[key[i] & 15]; }
    text[64] = '\n';
    bp_wipe(key, (bp_uint32)sizeof key);
    fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) { bp_wipe(text, (bp_uint32)sizeof text); return -1; }
    ok = write(fd, text, 65) == 65;
    ok = close(fd) == 0 && ok;
    bp_wipe(text, (bp_uint32)sizeof text);
    if (!ok) unlink(path);
    return ok ? 0 : -1;
}

/* ---- reading ---------------------------------------------------------------------------------------------------------- */

static bp_io_t *bpm_single_open(void *user, bp_uint16 number, int reason)
{
    (void)number;
    return reason == BP_OK ? (bp_io_t *)user : NULL;
}

static void bpm_single_close(void *user, bp_io_t *io)
{
    (void)user;
    (void)io;
}

static void bpm_single_source(bp_volume_source_t *src, bp_io_t *io)
{
    src->open = bpm_single_open;
    src->close = bpm_single_close;
    src->user = io;
}

static void bpm_params(bp_any_params_t *par)
{
    memset(par, 0, sizeof *par);
    par->secret = g_bpm_sec.have ? g_bpm_sec.bytes : NULL;
    par->secret_len = g_bpm_sec.len;
}

/* BP_ERR_PASSWORD from any of these means: ask for the secret (or a better one) and call again. */
static int bpm_info(bp_io_t *io, bp_archive_info_t *info)
{
    bp_volume_source_t src;
    bp_any_params_t par;
    bp_uint32 sidecars = 0;
    int kdf;
    if (bpm_peek(io, &kdf) != 8) return bp_archive_info(io, info);
    bpm_single_source(&src, io);
    bpm_params(&par);
    return bp_any_info_volumes(&src, &par, info, &sidecars);
}

static int bpm_list(bp_io_t *io, bp_list_fn fn, void *user)
{
    bp_volume_source_t src;
    bp_any_params_t par;
    int kdf;
    if (bpm_peek(io, &kdf) != 8) return bp_archive_list(io, fn, user);
    bpm_single_source(&src, io);
    bpm_params(&par);
    return bp_any_list_volumes(&src, &par, fn, user);
}

static int bpm_test_progress(bp_io_t *io, bp_test_fn fn, void *user, bp_progress_fn pfn, void *pdata)
{
    bp_volume_source_t src;
    bp_any_params_t par;
    int kdf;
    if (bpm_peek(io, &kdf) != 8) return bp_archive_test_progress(io, fn, user, pfn, pdata);
    bpm_single_source(&src, io);
    bpm_params(&par);
    return bp_any_test_volumes(&src, &par, fn, user, pfn, pdata);
}

static int bpm_extract_all_ex(bp_io_t *io, bp_extract_fn open_fn, bp_extract_done_status_fn done_fn, bp_progress_fn pfn, void *user)
{
    bp_volume_source_t src;
    bp_any_params_t par;
    int kdf;
    if (bpm_peek(io, &kdf) != 8) return bp_archive_extract_all_ex(io, open_fn, done_fn, pfn, user);
    bpm_single_source(&src, io);
    bpm_params(&par);
    return bp_any_extract_volumes(&src, &par, open_fn, done_fn, pfn, user);
}

/* ---- writing ---------------------------------------------------------------------------------------------------------- */

static bp_enc_writer_t *g_bpm_wr = NULL;

static void bpm_writer_abandon(void)
{
    if (g_bpm_wr != NULL) { bp_enc_close(g_bpm_wr); g_bpm_wr = NULL; }
}

/* An encrypted archive on io with the secret in g_bpm_sec.  profile (passwords only): 0 fast (19 MiB), 1 standard (64 MiB),
 * 2 strong (256 MiB).  method: BP_METHOD_*; level: the codec's effort (BoltLZ 1 fast / 2 balanced, Fluff 1 to 9, 0 default). */
static int bpm_open_writer(bp_io_t *io, int method, int level, int profile)
{
    bp_enc_create_t p;
    int rc;
    if (!g_bpm_sec.have) return BP_ERR_PASSWORD;
    memset(&p, 0, sizeof p);
    p.secret = g_bpm_sec.bytes;
    p.secret_len = g_bpm_sec.len;
    p.block_size = 0;                 /* the largest block the suite allows */
    if (g_bpm_sec.kind == 1) {
        p.kdf = BP_KDF_NONE;
        p.aead = BP_SUITE_S2;
    } else {
        p.kdf = BP_KDF_ARGON2ID;
        p.aead = BP_SUITE_S1;
        p.norm_version = BP_NORM_VERSION;
        p.lanes = 1;
        if (profile == 0) { p.m_cost_kib = 19456UL; p.t_cost = 2; }
        else if (profile == 2) { p.m_cost_kib = 262144UL; p.t_cost = 4; }
        else { p.m_cost_kib = 65536UL; p.t_cost = 3; }
    }
    rc = bp_enc_create(&g_bpm_wr, io, &p);
    if (rc == BP_OK) rc = bp_enc_set_method(g_bpm_wr, (bp_uint8)method, (bp_uint8)level);
    if (rc != BP_OK) bpm_writer_abandon();
    return rc;
}

static int bpm_add_entry_ex(bp_archive_t *ar, const char *name, bp_uint8 type, bp_uint8 platform, bp_io_t *io, bp_uint64 size,
                            bp_uint64 mtime, bp_uint16 flags)
{
    if (g_bpm_wr == NULL) return bp_archive_add_entry_ex(ar, name, type, platform, io, size, mtime, flags);
    return bp_enc_add_entry(g_bpm_wr, name, type, platform, io, size, mtime, flags);
}
#define bp_archive_add_entry_ex bpm_add_entry_ex

static int bpm_finalize(bp_archive_t *ar)
{
    int rc;
    if (g_bpm_wr == NULL) return bp_archive_finalize(ar);
    rc = bp_enc_finalize(g_bpm_wr);
    bp_enc_close(g_bpm_wr);
    g_bpm_wr = NULL;
    return rc;
}

#endif /* GUI_ENC_MAC_H */
