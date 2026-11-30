/*
 * gui_enc_retro.h -- encrypted archives (format 8, experimental) for the Amiga and Atari GUIs.  Strict C89, no system calls beyond
 * stdio, so it is compiled for the 68000 and tested on a Linux host (test/retro_gui_enc_tool.c) and in the emulators.
 *
 * These machines get the key-file suite only (Ascon-AEAD128, "S2"): a password needs Argon2id and 64 MiB of memory, which is out
 * of reach, so an archive made with a password is refused with a message.  The key is a file made elsewhere (boltpack keygen) and
 * copied over; the 68k programs cannot make one, because a key needs 256 bits from the operating system and these systems have no
 * random source.  For everything else that needs randomness (set ID, salt, nonces) the pool needs bytes: the user names a file of
 * random bytes (at least 32; made elsewhere, for example dd if=/dev/urandom bs=64 count=1) and it is imported, as --entropy-file
 * does on the command line.
 *
 *  - Reading: the bpr_* functions take the place of bp_archive_info_volumes / list_volumes / test_volumes / extract_volumes.  A
 *    plain archive takes the old call.  A format 8 archive needs the key in g_bpr_key: without one, or with a wrong one, the call
 *    returns BP_ERR_PASSWORD and the GUI asks for a key file and calls again; an archive made with a password returns
 *    BP_ERR_UNSUPPORTED_CIPHER.
 *  - Writing: bpr_open_writer, the bp_archive_add_entry_ex redirect and bpr_finalize make an encrypted archive (one file or a set of
 *    volumes) instead of a plain one.  The writer has a key slot of its own (bpr_load_write_key): a Create never touches the key of
 *    the archive that is open on screen.  BP_ERR_ENTROPY from bpr_open_writer means: ask for an entropy file
 *    (bpr_import_entropy_file) and call again.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Released under the BSD 2-Clause License
 */

#ifndef GUI_ENC_RETRO_H
#define GUI_ENC_RETRO_H

#include <stdio.h>
#include <string.h>

#include "../../core/archive_any.h"
#include "../../core/crypto/bp_entropy.h"

typedef struct {
    bp_uint8 key[32];
    int      have;
} bpr_key_t;

static bpr_key_t g_bpr_key;      /* the key of the archive being read */
static bpr_key_t g_bpr_wkey;     /* the key of the archive being made */

static void bpr_key_wipe(void)
{
    bp_wipe(&g_bpr_key, (bp_uint32)sizeof g_bpr_key);
    bp_enc_forget_keys();
}

static void bpr_wkey_wipe(void)
{
    bp_wipe(&g_bpr_wkey, (bp_uint32)sizeof g_bpr_wkey);
}

static int bpr_hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* A key file holds the 32 key bytes, or 64 hexadecimal digits and an optional line ending.  0 or -1. */
static int bpr_load_key_into(bpr_key_t *k, const char *path)
{
    unsigned char raw[512];
    size_t n, i;
    FILE *f;
    int ok = 0;
    bp_wipe(k, (bp_uint32)sizeof *k);
    if (path == NULL || path[0] == '\0') return -1;
    f = fopen(path, "rb");
    if (f == NULL) return -1;
    n = fread(raw, 1, sizeof raw, f);
    fclose(f);
    if (n == 32) {
        memcpy(k->key, raw, 32);
        ok = 1;
    } else {
        while (n > 0 && (raw[n - 1] == '\n' || raw[n - 1] == '\r' || raw[n - 1] == ' ' || raw[n - 1] == '\t')) n--;
        if (n == 64) {
            ok = 1;
            for (i = 0; i < 32; i++) {
                int h = bpr_hexval(raw[2 * i]), l = bpr_hexval(raw[2 * i + 1]);
                if (h < 0 || l < 0) { ok = 0; break; }
                k->key[i] = (bp_uint8)((h << 4) | l);
            }
        }
    }
    bp_wipe(raw, (bp_uint32)sizeof raw);
    if (!ok) { bp_wipe(k->key, 32); return -1; }
    k->have = 1;
    return 0;
}

/* The key of an archive that is to be read, or the key of an archive that is to be made (a slot of its own). */
static int bpr_load_key_file(const char *path)
{
    int rc = bpr_load_key_into(&g_bpr_key, path);
    bp_enc_forget_keys();
    return rc;
}

static int bpr_load_write_key(const char *path)
{
    return bpr_load_key_into(&g_bpr_wkey, path);
}

/* Import a file of random bytes into the entropy pool: at least 32 bytes whose first 64 show at least 20 different values (no random
 * file has fewer), up to 4 KiB read; weak_a and weak_b (the clock, whatever differs between runs) are mixed in without credit so two
 * runs with one file differ.  0, or -1 (unreadable, too short, or not random-looking).  Use a file once. */
static int bpr_import_entropy_file(const char *path, bp_uint32 weak_a, bp_uint32 weak_b)
{
    static bp_uint8 buf[4096];
    unsigned char seen[256];
    unsigned distinct = 0, i;
    size_t n;
    FILE *f;
    bp_uint8 w[8];
    if (path == NULL || path[0] == '\0') return -1;
    f = fopen(path, "rb");
    if (f == NULL) return -1;
    n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    memset(seen, 0, sizeof seen);
    for (i = 0; i < 64 && i < n; i++)
        if (!seen[buf[i]]) { seen[buf[i]] = 1; distinct++; }
    if (n < 32 || distinct < 20) {
        bp_wipe(buf, (bp_uint32)sizeof buf);
        return -1;
    }
    bp_entropy_import(buf, (bp_uint32)n);
    bp_wipe(buf, (bp_uint32)sizeof buf);
    w[0] = (bp_uint8)(weak_a >> 24); w[1] = (bp_uint8)(weak_a >> 16); w[2] = (bp_uint8)(weak_a >> 8); w[3] = (bp_uint8)weak_a;
    w[4] = (bp_uint8)(weak_b >> 24); w[5] = (bp_uint8)(weak_b >> 16); w[6] = (bp_uint8)(weak_b >> 8); w[7] = (bp_uint8)weak_b;
    bp_entropy_add(BP_ENT_WEAK, w, sizeof w, 0);
    bp_entropy_add_weak();
    return 0;
}

/* ---- reading ---------------------------------------------------------------------------------------------------------- */

static void bpr_params(bp_any_params_t *par)
{
    memset(par, 0, sizeof *par);
    par->secret = g_bpr_key.have ? g_bpr_key.key : NULL;
    par->secret_len = g_bpr_key.have ? 32UL : 0UL;
}

static int bpr_info_volumes(const bp_volume_source_t *src, bp_archive_info_t *info, bp_uint32 *sidecars)
{
    bp_any_params_t par;
    bpr_params(&par);
    return bp_any_info_volumes(src, &par, info, sidecars);
}

static int bpr_list_volumes(const bp_volume_source_t *src, bp_list_fn fn, void *user)
{
    bp_any_params_t par;
    bpr_params(&par);
    return bp_any_list_volumes(src, &par, fn, user);
}

static int bpr_test_volumes(const bp_volume_source_t *src, bp_test_fn fn, void *user, bp_progress_fn pfn, void *pdata)
{
    bp_any_params_t par;
    bpr_params(&par);
    return bp_any_test_volumes(src, &par, fn, user, pfn, pdata);
}

static int bpr_extract_volumes(const bp_volume_source_t *src, bp_extract_fn open_fn, bp_extract_done_status_fn done_fn,
                               bp_progress_fn pfn, void *user)
{
    bp_any_params_t par;
    bpr_params(&par);
    return bp_any_extract_volumes(src, &par, open_fn, done_fn, pfn, user);
}

/* ---- writing ---------------------------------------------------------------------------------------------------------- */

static bp_enc_writer_t *g_bpr_wr = NULL;

static void bpr_writer_abandon(void)
{
    if (g_bpr_wr != NULL) { bp_enc_close(g_bpr_wr); g_bpr_wr = NULL; }
    bpr_wkey_wipe();
}

/* An encrypted archive with the key in g_bpr_wkey: on io (one file), or, when sink is not NULL, as a set of volumes of at most
 * volume_size bytes.  method: BP_METHOD_*; level: the codec's effort (0 the default).  BP_ERR_ENTROPY: the pool has no bytes. */
static int bpr_open_writer(bp_io_t *io, const bp_volume_sink_t *sink, bp_uint64 volume_size, int method, int level)
{
    bp_enc_create_t p;
    int rc;
    if (!g_bpr_wkey.have) return BP_ERR_PASSWORD;
    memset(&p, 0, sizeof p);
    p.aead = BP_SUITE_S2;
    p.kdf = BP_KDF_NONE;
    p.secret = g_bpr_wkey.key;
    p.secret_len = 32UL;
    p.block_size = 0UL;                 /* the largest block the suite allows */
    p.sink = sink;
    p.volume_size = volume_size;
    rc = bp_enc_create(&g_bpr_wr, io, &p);
    if (rc == BP_OK) rc = bp_enc_set_method(g_bpr_wr, (bp_uint8)method, (bp_uint8)level);
    if (rc != BP_OK && g_bpr_wr != NULL) { bp_enc_close(g_bpr_wr); g_bpr_wr = NULL; }   /* the key stays: the caller may try again (BP_ERR_ENTROPY) */
    return rc;
}

static int bpr_add_entry_ex(bp_archive_t *ar, const char *name, bp_uint8 type, bp_uint8 platform, bp_io_t *io, bp_uint64 size,
                            bp_uint64 mtime, bp_uint16 flags)
{
    if (g_bpr_wr == NULL) return bp_archive_add_entry_ex(ar, name, type, platform, io, size, mtime, flags);
    return bp_enc_add_entry(g_bpr_wr, name, type, platform, io, size, mtime, flags);
}
#define bp_archive_add_entry_ex bpr_add_entry_ex

static int bpr_finalize(bp_archive_t *ar)
{
    int rc;
    if (g_bpr_wr == NULL) return bp_archive_finalize(ar);
    rc = bp_enc_finalize(g_bpr_wr);
    bp_enc_close(g_bpr_wr);
    g_bpr_wr = NULL;
    bpr_wkey_wipe();
    return rc;
}

#endif /* GUI_ENC_RETRO_H */
