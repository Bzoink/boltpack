/*
 * archiver_enc.c -- reader for encrypted archives (format 8), see archiver_enc.h
 *
 * ANSI C (C89/C90) only.  The structure mirrors the format 7 volume reader of archiver.c
 * (lazy volume loading through a bp_volume_source_t, offsets as bp_uint64) and follows the
 * normative order of checks of the format draft, section 8: volume headers and trailers,
 * key headers, one KDF run, the verifier, the end structure (crc, magic and tag before any
 * locator field is used), the table chunks (table_hash over their tags before any chunk is
 * parsed), then each entry.  Entries are read once, in archive order: frames are opened as
 * they are walked, their tags are hashed incrementally into the commit, and an entry is
 * reported as read only after the commit and the trailer have been compared with the table
 * record (before the payload CRC-32).  Every allocation is bounded by the per-kind frame
 * limits (bp_frame_body_limits) and the entry's block size before it is made.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include <stdlib.h>
#include <string.h>

#include "archiver_enc.h"
#include "archive_name.h"
#include "bp_metadata.h"
#include "crypto/bp_entropy.h"
#ifdef BP_ENC_CODECS
#include "compress.h"
#include "boltlite.h"
#include "fluff.h"
#elif defined(BP_MINI_ENCRYPTION)
#include "mini/compress.h"
#ifdef BP_CRYPTO_S1
#error "Mini's in-place frame buffers require an S2-only build"
#endif
#endif

#define ENC_VH        32U   /* volume header */
#define ENC_KH        52U   /* key header */
#define ENC_BODY0     84U   /* first structure of every volume body */
#define ENC_FLUFF_DEFAULT_LEVEL 8   /* the level of the format 7 writer when none is stored */
#define ENC_VT        32U   /* volume trailer */
#define ENC_ENDREC    48U
#define ENC_TABLE_HDR 16U
#define ENC_REC_TAIL  63U   /* table record after name_len + name */
#define ENC_MAX_VOLNUM 999U
#define ENC_FLAG_LAST 0x0001U

/* ---- small helpers ----------------------------------------------------- */

static bp_uint32 enc_crc32(bp_uint32 crc, const bp_uint8 *data, bp_uint32 len)
{
#ifdef BP_ENC_CODECS
    return bp_crc32(crc, data, len);
#elif defined(BP_MINI_ENCRYPTION)
    return bp_mini_crc32(crc, data, len);
#else
    static bp_uint32 table[256];
    static int ready;
    bp_uint32 i;
    if (!ready) {
        bp_uint32 n, k, c;
        for (n = 0; n < 256; n++) {
            c = n;
            for (k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320UL ^ (c >> 1)) : (c >> 1);
            table[n] = c;
        }
        ready = 1;
    }
    crc = ~crc;
    for (i = 0; i < len; i++) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
#endif
}

static int enc_io_read(bp_io_t *io, void *buf, bp_uint32 count)
{
    long n;
    if (count == 0) return BP_OK;
    n = io->read(io->handle, buf, count);
    return (n == (long)count) ? BP_OK : BP_ERR_TRUNCATED;
}

static int enc_io_write(bp_io_t *io, const void *buf, bp_uint32 count)
{
    long n;
    if (count == 0) return BP_OK;
    n = io->write(io->handle, buf, count);
    return (n == (long)count) ? BP_OK : BP_ERR_IO;
}

static int enc_io_seek(bp_io_t *io, bp_uint64 offset)
{
    bp_off_t off = bp_u64_to_off(offset);
    if (off < 0) return BP_ERR_OVERFLOW;
    return io->seek(io->handle, off, 0) == 0 ? BP_OK : BP_ERR_IO;
}

static bp_uint64 enc_add32(bp_uint64 a, bp_uint32 b)
{
    return bp_u64_add(a, bp_u64_from_u32(b));
}

static int enc_eq64(bp_uint64 a, bp_uint64 b)
{
    return a.lo == b.lo && a.hi == b.hi;
}

static long enc_discard_write(void *handle, const void *buf, bp_uint32 count)
{
    (void)handle;
    (void)buf;
    return (long)count;
}

bp_io_t *bp_enc_dry_run_stream(void)
{
    static bp_io_t discard_io = { NULL, enc_discard_write, NULL, NULL, NULL };
    return &discard_io;
}

static int enc_is_dry_run(bp_io_t *out)
{
    if (out == bp_enc_dry_run_stream()) return 1;
#ifdef BP_ENC_CODECS
    if (out == bp_archive_dry_run_stream()) return 1;
#endif
    return 0;
}

/* Map the crypto layer's statuses to the archive layer's. */
static int enc_map_crypto(int rc)
{
    if (rc == BP_CRYPTO_OK) return BP_OK;
    if (rc == BP_CRYPTO_E_UNSUPPORTED || rc == BP_CRYPTO_E_LIMIT) return BP_ERR_UNSUPPORTED_CIPHER;
    if (rc == BP_CRYPTO_E_AUTH) return BP_ERR_CORRUPT;
    if (rc == BP_CRYPTO_E_NOMEM) return BP_ERR_NOMEM;
    if (rc == BP_CRYPTO_E_ARG) return BP_ERR_INVALID_ARG;
    return BP_ERR_CORRUPT;
}

/* ---- the reader state ---------------------------------------------------- */

typedef struct {
    bp_entry_t e;            /* name malloc'd; block_size is only known from the entry header */
    bp_uint32  frame_size;   /* the entry header frame's stored size (header_size of the record) */
    bp_uint8   commit[16];
} enc_rec;

typedef struct {
    bp_volume_source_t src;
    const bp_enc_params_t *par;
    const bp_kdf_limits *limits;
    bp_io_t   *io;           /* current volume */
    int        cur;          /* current volume number, -1 = none */
    bp_uint64  size;
    bp_uint64  body_end;     /* size - trailer */
    bp_uint64  pos;
    int        have_set;
    bp_uint64  set_id;
    bp_uint16  count;        /* volume count, 0 until the end record is read */
    bp_uint16  last;
    bp_uint8   creator[4];
    bp_uint64  last_size;
    int        have_keys;
    bp_uint8   keyhdr[ENC_KH];
    bp_keyparams kp;
    bp_keys    keys;
    int        aead;
    bp_uint32  nl;
    bp_uint64  es_off;       /* the end structure's offset in the last volume */
    bp_uint16  table_volume;
    bp_uint32  table_crc;
    bp_uint64  table_offset, table_size;
    bp_uint32  entry_count, revision, chunks;
    bp_uint8   table_hash[16];
    bp_uint64  total_orig, total_comp;
    bp_uint32 *chunk_counts; /* records per table chunk (the boundaries an append keeps) */
    bp_uint32  entry_frames; /* frames of entries read so far (the budget's count) */
    enc_rec   *recs;
    bp_uint8  *wire;         /* nonce | ciphertext | tag | fcrc of the frame being read */
    bp_uint32  wire_cap;
    bp_uint8  *plain;
    bp_uint32  plain_cap;
} encr_t;

typedef struct {
    bp_uint8   env[8];
    bp_uint8   kind, fflags;
    bp_uint32  ln;           /* envelope length: nonce + plaintext + tag */
    bp_uint32  pt_len;
    bp_uint32  size;         /* stored size: 8 + ln + 4 */
    bp_uint8  *nonce, *ct, *tag;
    bp_uint16  vol;
    bp_uint64  start;
    int        first_in_vol, last_in_vol;
} enc_frame;

static void enc_close_io(encr_t *r)
{
    if (r->io != NULL && r->src.close != NULL) r->src.close(r->src.user, r->io);
    r->io = NULL;
    r->cur = -1;
}

static void enc_free(encr_t *r)
{
    bp_uint32 i;
    enc_close_io(r);
    if (r->recs != NULL) {
        for (i = 0; i < r->entry_count; i++) free(r->recs[i].e.name);
        free(r->recs);
        r->recs = NULL;
    }
    free(r->wire);
#ifndef BP_MINI_ENCRYPTION
    free(r->plain);
#endif
    free(r->chunk_counts);
    r->chunk_counts = NULL;
    r->wire = r->plain = NULL;
    bp_wipe(&r->keys, (bp_uint32)sizeof r->keys);
}

static void enc_init(encr_t *r, const bp_volume_source_t *src, const bp_enc_params_t *par)
{
    memset(r, 0, sizeof(*r));
    r->src = *src;
    r->par = par;
    r->limits = par != NULL ? par->limits : NULL;
    r->cur = -1;
}

static int enc_reserve(bp_uint8 **buf, bp_uint32 *cap, bp_uint32 need)
{
    bp_uint8 *p;
    if (need <= *cap && *buf != NULL) return BP_OK;
    if ((bp_uint32)(size_t)need != need) return BP_ERR_NOMEM;
#ifdef BP_MINI_ENCRYPTION
    /* These are scratch buffers. Release the old allocation before growing. */
    free(*buf);
    *buf = NULL;
    *cap = 0;
#endif
    p = (bp_uint8 *)malloc((size_t)need);
    if (p == NULL) return BP_ERR_NOMEM;
    free(*buf);
    *buf = p;
    *cap = need;
    return BP_OK;
}

static int enc_array_fits(bp_uint32 count, size_t item_size)
{
    return count <= (size_t)-1 / item_size;
}

/* ---- volumes ------------------------------------------------------------- */

typedef struct {
    bp_uint16 number;
    int       last;
    bp_uint64 size;
    bp_uint64 set_id;
    bp_uint8  hdr[ENC_VH];
    bp_uint8  keyhdr[ENC_KH];
} encvol_t;

/* Validate the header, trailer and key header of one volume stream. */
static int enc_check_volume(encr_t *r, bp_io_t *io, encvol_t *vi)
{
    bp_uint8 t[ENC_VT];
    bp_uint8 *h = vi->hdr, *k = vi->keyhdr;
    bp_off_t end;
    bp_uint16 tflags;
    bp_keyparams kp;
    int i, rc;

    if (io->seek(io->handle, 0, 0) != 0) return BP_ERR_IO;
    if (enc_io_read(io, h, ENC_VH) != BP_OK) return BP_ERR_MAGIC;
    if (h[0] != BP_MAGIC_0 || h[1] != BP_MAGIC_1 || h[2] != BP_MAGIC_2 || h[3] != BP_MAGIC_3)
        return BP_ERR_MAGIC;
    if (bp_read_le16(h + 4) == BP_FORMAT7_VERSION) return BP_ERR_NOT_ENCRYPTED;
    if (bp_read_le16(h + 4) != 8) return BP_ERR_VERSION;
    if (bp_read_le32(h + 28) != enc_crc32(0, h, 28)) return BP_ERR_CORRUPT;
    if (bp_read_le16(h + 6) != 0) return BP_ERR_CORRUPT;
    for (i = 22; i < 28; i++) if (h[i] != 0) return BP_ERR_CORRUPT;
    vi->set_id = bp_read_le64(h + 8);
    vi->number = bp_read_le16(h + 16);
    if (bp_u64_is_zero(vi->set_id) || vi->number > ENC_MAX_VOLNUM) return BP_ERR_CORRUPT;
    if (r->have_set && !enc_eq64(vi->set_id, r->set_id)) return BP_ERR_VOLUME;   /* another set: before its key header is compared */

    if (io->seek(io->handle, 0, 2) != 0) return BP_ERR_IO;
    end = io->tell(io->handle);
    if (end < 0) return BP_ERR_IO;
    vi->size = bp_off_to_u64(end);
    if (bp_u64_cmp(vi->size, bp_u64_from_u32(ENC_BODY0 + ENC_VT + 1)) < 0) return BP_ERR_TRUNCATED;
    if (enc_io_seek(io, bp_u64_sub(vi->size, bp_u64_from_u32(ENC_VT))) != BP_OK) return BP_ERR_IO;
    if (enc_io_read(io, t, ENC_VT) != BP_OK) return BP_ERR_TRUNCATED;
    if (t[28] != 0x42 || t[29] != 0x56 || t[30] != 0x4F || t[31] != 0x4C ||
        bp_read_le32(t + 24) != enc_crc32(0, t, 24))
        return BP_ERR_TRUNCATED;   /* no trailer at the end: a cut-off or extended volume */
    tflags = bp_read_le16(t + 10);
    if ((tflags & ~ENC_FLAG_LAST) != 0 || bp_read_le32(t + 12) != 0) return BP_ERR_CORRUPT;
    if (!enc_eq64(bp_read_le64(t), vi->set_id) || bp_read_le16(t + 8) != vi->number) return BP_ERR_CORRUPT;
    if (!enc_eq64(bp_read_le64(t + 16), vi->size)) return BP_ERR_TRUNCATED;
    vi->last = (tflags & ENC_FLAG_LAST) != 0;

    /* the key header: the same bytes in every volume of a set */
    if (enc_io_seek(io, bp_u64_from_u32(ENC_VH)) != BP_OK) return BP_ERR_IO;
    if (enc_io_read(io, k, ENC_KH) != BP_OK) return BP_ERR_TRUNCATED;
    if (k[0] != 0x42 || k[1] != 0x4B || k[2] != 0x45 || k[3] != 0x59 ||
        bp_read_le32(k + 48) != enc_crc32(0, k, 48))
        return BP_ERR_CORRUPT;
    if (k[4] != 1) return BP_ERR_VERSION;
    if (k[7] != 1) return BP_ERR_CORRUPT;
    memset(&kp, 0, sizeof kp);
    kp.kdf = k[5];
    kp.aead = k[6];
    kp.m_cost_kib = bp_read_le32(k + 8);
    kp.t_cost = bp_read_le16(k + 12);
    kp.lanes = k[14];
    kp.norm_version = k[15];
    memcpy(kp.salt, k + 16, 16);
    rc = bp_keyparams_check(&kp, r->limits);
    if (rc == BP_CRYPTO_E_UNSUPPORTED || rc == BP_CRYPTO_E_LIMIT) return BP_ERR_UNSUPPORTED_CIPHER;
    if (rc != BP_CRYPTO_OK) return BP_ERR_CORRUPT;
    if (r->have_keys && memcmp(r->keyhdr, k, ENC_KH) != 0) return BP_ERR_CORRUPT;
    return BP_OK;
}

/* Make volume `req` (or the last volume) current; retries through the source. */
static int enc_load(encr_t *r, bp_uint16 req)
{
    int reason = BP_OK;
    encvol_t vi;

    if (r->io != NULL) {
        if (req == BP_VOLUME_LAST_REQUEST && r->count != 0 && r->cur == (int)r->last) return BP_OK;
        if (req != BP_VOLUME_LAST_REQUEST && r->cur == (int)req) return BP_OK;
    }
    enc_close_io(r);
    if (req == BP_VOLUME_LAST_REQUEST && r->count != 0) req = r->last;
    for (;;) {
        bp_uint16 ask = (r->count != 0 && req == r->last) ? (bp_uint16)BP_VOLUME_LAST_REQUEST : req;
        bp_io_t *io = r->src.open(r->src.user, ask, reason);
        int rc;
        if (io == NULL) return reason != BP_OK ? reason : BP_ERR_VOLUME;
        rc = enc_check_volume(r, io, &vi);
        if (rc == BP_OK && r->have_set && !enc_eq64(vi.set_id, r->set_id)) rc = BP_ERR_VOLUME;
        if (rc == BP_OK && req == BP_VOLUME_LAST_REQUEST && !vi.last) rc = BP_ERR_VOLUME;
        if (rc == BP_OK && req != BP_VOLUME_LAST_REQUEST && vi.number != req) rc = BP_ERR_VOLUME;
        if (rc == BP_OK && r->count != 0 && (vi.last != 0) != (vi.number == r->last)) rc = BP_ERR_CORRUPT;
        if (rc == BP_OK) {
            r->io = io;
            r->cur = (int)vi.number;
            r->size = vi.size;
            r->body_end = bp_u64_sub(vi.size, bp_u64_from_u32(ENC_VT));
            r->pos = vi.size;   /* unknown until positioned */
            if (!r->have_set) {
                r->have_set = 1;
                r->set_id = vi.set_id;
            }
            if (!r->have_keys) {
                r->have_keys = 1;
                memcpy(r->keyhdr, vi.keyhdr, ENC_KH);
            }
            if (vi.last) memcpy(r->creator, vi.hdr + 18, 4);
            return BP_OK;
        }
        if (r->src.close != NULL) r->src.close(r->src.user, io);
        if (rc == BP_ERR_UNSUPPORTED_CIPHER) return rc;
        reason = rc;
    }
}

static int enc_seek(encr_t *r, bp_uint16 vol, bp_uint64 off)
{
    int rc = enc_load(r, vol);
    if (rc != BP_OK) return rc;
    if (bp_u64_cmp(off, bp_u64_from_u32(ENC_BODY0)) < 0 || bp_u64_cmp(off, r->body_end) > 0)
        return BP_ERR_CORRUPT;
    rc = enc_io_seek(r->io, off);
    if (rc != BP_OK) return rc;
    r->pos = off;
    return BP_OK;
}

/* Position at the start of the next structure, moving to the next volume when the body is used up. */
static int enc_begin(encr_t *r)
{
    if (bp_u64_cmp(r->pos, r->body_end) < 0) return BP_OK;
    if (r->cur < 0 || r->count == 0 || r->cur >= (int)r->last) return BP_ERR_CORRUPT;
    return enc_seek(r, (bp_uint16)(r->cur + 1), bp_u64_from_u32(ENC_BODY0));
}

static int enc_avail(const encr_t *r, bp_uint32 len)
{
    return bp_u64_cmp(bp_u64_sub(r->body_end, r->pos), bp_u64_from_u32(len)) >= 0;
}

static int enc_read(encr_t *r, void *buf, bp_uint32 len)
{
    int rc;
    if (!enc_avail(r, len)) return BP_ERR_CORRUPT;
    rc = enc_io_read(r->io, buf, len);
    if (rc != BP_OK) return rc;
    r->pos = enc_add32(r->pos, len);
    return BP_OK;
}

/* Where does the structure after the one that just ended begin? */
static void enc_next_location(const encr_t *r, bp_uint16 *vol, bp_uint64 *off)
{
    if (bp_u64_cmp(r->pos, r->body_end) >= 0 && r->cur < (int)r->last) {
        *vol = (bp_uint16)(r->cur + 1);
        *off = bp_u64_from_u32(ENC_BODY0);
    } else {
        *vol = (bp_uint16)r->cur;
        *off = r->pos;
    }
}

/* ---- frames -------------------------------------------------------------- */

#define ENC_KINDS_ENTRY  ((1 << BP_KIND_BLOCK) | (1 << BP_KIND_ENTRY_TRAILER))

/* Read one frame at the current position: the envelope, the per-kind length limits (and max_pt where the
 * caller knows more), the stored bytes and fcrc.  Nothing is opened. */
static int enc_read_frame(encr_t *r, int kinds, bp_uint32 max_pt, enc_frame *f)
{
    bp_uint32 lo, hi, remain_ok;
    int rc;

    rc = enc_begin(r);
    if (rc != BP_OK) return rc;
    f->vol = (bp_uint16)r->cur;
    f->start = r->pos;
    f->first_in_vol = r->pos.hi == 0 && r->pos.lo == ENC_BODY0;
    rc = enc_read(r, f->env, 8);
    if (rc != BP_OK) return rc;
    f->kind = f->env[0];
    f->fflags = f->env[1];
    if (f->kind > 5 || (kinds & (1 << f->kind)) == 0 || f->env[2] != 0 || f->env[3] != 0 ||
        (f->fflags & 0xFE) != 0 || (f->fflags != 0 && f->kind != BP_KIND_BLOCK))
        return BP_ERR_CORRUPT;
    f->ln = bp_read_le32(f->env + 4);
    if (bp_frame_body_limits(r->aead, f->kind, &lo, &hi) != BP_CRYPTO_OK) return BP_ERR_CORRUPT;
    if (f->kind == BP_KIND_BLOCK && max_pt != 0 && max_pt < hi) hi = max_pt;
    if (f->ln < r->nl + 16U) return BP_ERR_CORRUPT;
    f->pt_len = f->ln - r->nl - 16U;
    if (f->pt_len < lo || f->pt_len > hi) return BP_ERR_CORRUPT;
    f->size = 8U + f->ln + 4U;
    remain_ok = f->ln + 4U;
    if (!enc_avail(r, remain_ok)) return BP_ERR_CORRUPT;
    rc = enc_reserve(&r->wire, &r->wire_cap, remain_ok);
    if (rc != BP_OK) return rc;
    rc = enc_read(r, r->wire, remain_ok);
    if (rc != BP_OK) return rc;
    if (bp_read_le32(r->wire + f->ln) != enc_crc32(enc_crc32(0, f->env, 8), r->wire, f->ln))
        return BP_ERR_CORRUPT;
    f->nonce = r->wire;
    f->ct = r->wire + r->nl;
    f->tag = r->wire + f->ln - 16U;
    f->last_in_vol = bp_u64_cmp(r->pos, r->body_end) >= 0;
    return BP_OK;
}

/* Open the frame just read into r->plain. */
static int enc_open(encr_t *r, const enc_frame *f, const bp_uint8 *extra, bp_uint32 extra_len)
{
#ifdef BP_MINI_ENCRYPTION
    /* The S2 implementation supports exact in-place opening. The nonce and
     * tag are outside the ciphertext, so both remain available after open. */
    r->plain = f->ct;
    return enc_map_crypto(bp_frame_open(&r->keys, f->env, extra, extra_len,
                          f->nonce, f->ct, f->pt_len, f->tag, r->plain));
#else
    int rc = enc_reserve(&r->plain, &r->plain_cap, f->pt_len != 0 ? f->pt_len : 1U);
    if (rc != BP_OK) return rc;
    rc = bp_frame_open(&r->keys, f->env, extra, extra_len, f->nonce, f->ct, f->pt_len, f->tag, r->plain);
    return enc_map_crypto(rc);
#endif
}

/* ---- opening a set ------------------------------------------------------- */

/* One key derivation per set per process (docs/encryption.md section 8): a command that opens the set more than once (a name preflight, a
 * listing, the extraction) would otherwise run the Argon2id derivation each time.  The last derivation is kept, with the key header and
 * the secret it came from, until bp_enc_forget_keys(); a different header, secret or limit derives again. */
static struct {
    int            valid;
    bp_uint8       keyhdr[ENC_KH];
    bp_uint8       set8[8];
    bp_uint8       secret[1024];
    bp_uint32      secret_len;
    int            have_lim;
    bp_kdf_limits  lim;
    bp_keys        keys;
    bp_uint8       verifier[16];
} g_kcache;

#ifdef BP_CRYPTO_TESTING
static unsigned g_kdf_runs;
unsigned bp_enc_test_kdf_runs(void) { return g_kdf_runs; }
#endif

void bp_enc_forget_keys(void)
{
    bp_wipe(&g_kcache, (bp_uint32)sizeof g_kcache);
}

static int enc_derive(bp_keys *out, bp_uint8 verifier[16], const bp_keyparams *kp, const bp_uint8 *keyhdr, const bp_uint8 set8[8],
                      const bp_uint8 *secret, bp_uint32 secret_len, const bp_kdf_limits *lim)
{
    int rc;
    if (g_kcache.valid && secret != NULL && secret_len == g_kcache.secret_len && memcmp(keyhdr, g_kcache.keyhdr, ENC_KH) == 0 &&
        memcmp(set8, g_kcache.set8, 8) == 0 && memcmp(secret, g_kcache.secret, secret_len) == 0 &&
        (lim != NULL) == (g_kcache.have_lim != 0) && (lim == NULL || memcmp(lim, &g_kcache.lim, sizeof g_kcache.lim) == 0)) {
        *out = g_kcache.keys;
        memcpy(verifier, g_kcache.verifier, 16);
        return BP_CRYPTO_OK;
    }
#ifdef BP_CRYPTO_TESTING
    g_kdf_runs++;
#endif
    rc = bp_keys_derive(out, verifier, kp, set8, secret, secret_len, lim);
    if (rc == BP_CRYPTO_OK && secret != NULL && secret_len <= sizeof g_kcache.secret) {
        bp_wipe(&g_kcache, (bp_uint32)sizeof g_kcache);
        g_kcache.valid = 1;
        memcpy(g_kcache.keyhdr, keyhdr, ENC_KH);
        memcpy(g_kcache.set8, set8, 8);
        memcpy(g_kcache.secret, secret, secret_len);
        g_kcache.secret_len = secret_len;
        g_kcache.have_lim = lim != NULL;
        if (lim != NULL) g_kcache.lim = *lim;
        g_kcache.keys = *out;
        memcpy(g_kcache.verifier, verifier, 16);
    }
    return rc;
}

/* table_size / (3 + ENC_REC_TAIL) = table_size / 66 (a record has at least a 2-byte length, one name byte and the fixed tail), in 64 bits,
 * saturated at 2^32 - 1: 2^32 = 66 * 65,075,262 + 4. */
static bp_uint32 enc_max_entries(bp_uint64 size)
{
    bp_uint32 hi = size.hi, lo = size.lo, q, q2;
    if (hi >= 66U) return 0xFFFFFFFFUL;
    q = hi * 65075262UL;                                   /* at most 65 * 65,075,262, below 2^32 */
    q2 = lo / 66U + (hi * 4U + lo % 66U) / 66U;
    if (q > 0xFFFFFFFFUL - q2) return 0xFFFFFFFFUL;
    return q + q2;
}

#ifdef BP_CRYPTO_TESTING
bp_uint32 bp_enc_test_max_entries(bp_uint32 hi, bp_uint32 lo)
{
    bp_uint64 v;
    v.hi = hi; v.lo = lo;
    return enc_max_entries(v);
}
#endif

static int enc_open_set(encr_t *r)
{
    bp_uint8 e[16 + 16 + 16 + ENC_ENDREC + 8];
    bp_uint8 *nonce, *tag, *thash, *rec;
    bp_uint8 env5[8], extra[64], verifier[16];
    bp_uint32 es_size;
    bp_uint64 off;
    bp_uint8 *k;
    int rc;

    if (r->par == NULL || r->par->secret == NULL) {
        /* still validate the set first so that "not an archive" wins over "no password" */
        rc = enc_load(r, BP_VOLUME_LAST_REQUEST);
        if (rc != BP_OK) return rc;
        return BP_ERR_PASSWORD;
    }
    rc = enc_load(r, BP_VOLUME_LAST_REQUEST);
    if (rc != BP_OK) return rc;
    r->last = (bp_uint16)r->cur;
    r->last_size = r->size;
    k = r->keyhdr;
    memset(&r->kp, 0, sizeof r->kp);
    r->kp.kdf = k[5];
    r->kp.aead = k[6];
    r->kp.m_cost_kib = bp_read_le32(k + 8);
    r->kp.t_cost = bp_read_le16(k + 12);
    r->kp.lanes = k[14];
    r->kp.norm_version = k[15];
    memcpy(r->kp.salt, k + 16, 16);
    r->aead = r->kp.aead;
    r->nl = bp_suite_nonce_len(r->aead);
    {
        bp_uint8 set8[8];
        bp_write_le64(set8, r->set_id);
        rc = enc_derive(&r->keys, verifier, &r->kp, k, set8, r->par->secret, r->par->secret_len, r->limits);
        if (rc == BP_CRYPTO_E_ARG) return BP_ERR_PASSWORD;   /* a secret of the wrong kind: a password for a key archive */
        if (rc != BP_CRYPTO_OK) return enc_map_crypto(rc);
        if (!bp_ct_equal(verifier, k + 32, 16)) return BP_ERR_PASSWORD;
    }

    /* the end structure: crc, magic and tag before any locator field is used */
    es_size = r->nl + 16U + 16U + ENC_ENDREC;
    if (bp_u64_cmp(r->body_end, bp_u64_from_u32(ENC_BODY0 + es_size)) < 0) return BP_ERR_CORRUPT;
    off = bp_u64_sub(r->body_end, bp_u64_from_u32(es_size));
    rc = enc_io_seek(r->io, off);
    if (rc != BP_OK) return rc;
    rc = enc_io_read(r->io, e, es_size);
    if (rc != BP_OK) return rc;
    r->pos = r->body_end;
    nonce = e;
    tag = e + r->nl;
    thash = tag + 16;
    rec = thash + 16;
    if (rec[44] != 0x54 || rec[45] != 0x4C || rec[46] != 0x4F || rec[47] != 0x42 ||
        bp_read_le32(rec + 40) != enc_crc32(0, rec, 40))
        return BP_ERR_CORRUPT;
    env5[0] = BP_KIND_END; env5[1] = 0; env5[2] = 0; env5[3] = 0;
    bp_write_le32(env5 + 4, r->nl + 16U);
    memcpy(extra, rec, ENC_ENDREC);
    memcpy(extra + ENC_ENDREC, thash, 16);
    rc = bp_frame_open(&r->keys, env5, extra, ENC_ENDREC + 16U, nonce, NULL, 0, tag, NULL);
    if (rc != BP_CRYPTO_OK) return BP_ERR_CORRUPT;
    if (!enc_eq64(bp_read_le64(rec), r->set_id)) return BP_ERR_CORRUPT;
    r->count = bp_read_le16(rec + 8);
    if (r->count == 0 || r->count > BP_VOLUME_MAX_COUNT || r->count != (bp_uint16)(r->last + 1))
        return BP_ERR_CORRUPT;
    r->table_volume = bp_read_le16(rec + 10);
    r->table_crc = bp_read_le32(rec + 12);
    r->table_offset = bp_read_le64(rec + 16);
    r->table_size = bp_read_le64(rec + 24);
    r->entry_count = bp_read_le32(rec + 32);
    r->revision = bp_read_le32(rec + 36);
    memcpy(r->table_hash, thash, 16);
    r->es_off = off;
    if (r->table_volume >= r->count || bp_u64_cmp(r->table_offset, bp_u64_from_u32(ENC_BODY0)) < 0 ||
        bp_u64_cmp(r->table_size, bp_u64_from_u32(8U + r->nl + ENC_TABLE_HDR + 16U + 4U)) < 0)
        return BP_ERR_CORRUPT;
    if (r->table_volume == r->last && bp_u64_cmp(r->table_offset, off) >= 0) return BP_ERR_CORRUPT;
    /* every record is at least 66 bytes: the count is bounded by the (authenticated) table size */
    if (r->entry_count > enc_max_entries(r->table_size)) return BP_ERR_CORRUPT;
    return BP_OK;
}

/* The table: pass 1 walks the chunk frames (fcrc, lengths) and verifies table_hash, table_size and
 * table_crc over their stored bytes before any chunk is opened; pass 2 opens and parses them. */
static int enc_read_table(encr_t *r)
{
    bp_uint8 (*tags)[16] = NULL;
    bp_uint32 ntags = 0, cap = 0, i, ci;
    bp_uint32 crc = 0;
    bp_uint64 stored = BP_UINT64_ZERO;
    bp_hash_ctx hc;
    bp_uint8 hash[16];
    bp_uint32 rec_i = 0;
    bp_uint64 prev_off = BP_UINT64_ZERO;
    bp_uint16 prev_vol = 0;
    bp_metadata_group_t group = { NULL, 0, 0, NULL, 0 };
    int rc;
    enc_frame f;

    rc = enc_seek(r, r->table_volume, r->table_offset);
    if (rc != BP_OK) return rc;
    for (;;) {
        bp_uint16 nv;
        bp_uint64 no;
        rc = enc_read_frame(r, 1 << BP_KIND_TABLE_CHUNK, 0, &f);
        if (rc != BP_OK) goto done;
        stored = enc_add32(stored, f.size);
        if (bp_u64_cmp(stored, r->table_size) > 0) { rc = BP_ERR_CORRUPT; goto done; }
        crc = enc_crc32(crc, f.env, 8);
        crc = enc_crc32(crc, r->wire, f.ln + 4U);
        if (ntags == cap) {
            bp_uint8 (*n)[16];
            bp_uint32 nc = cap == 0 ? 8U : cap * 2U;
            if (nc > 0x0FFFFFFFUL / 16U) { rc = BP_ERR_CORRUPT; goto done; }
            if (!enc_array_fits(nc, sizeof *tags)) { rc = BP_ERR_NOMEM; goto done; }
            n = (bp_uint8 (*)[16])realloc(tags, (size_t)nc * 16U);
            if (n == NULL) { rc = BP_ERR_NOMEM; goto done; }
            tags = n;
            cap = nc;
        }
        memcpy(tags[ntags++], f.tag, 16);
        enc_next_location(r, &nv, &no);
        if (nv == r->last && enc_eq64(no, r->es_off)) break;
        if (nv > r->last || (nv == r->last && bp_u64_cmp(no, r->es_off) > 0)) { rc = BP_ERR_CORRUPT; goto done; }
    }
    if (!enc_eq64(stored, r->table_size) || crc != r->table_crc) { rc = BP_ERR_CORRUPT; goto done; }
    rc = bp_hash_init(&hc, r->aead, NULL, NULL, 0, 16);
    if (rc != BP_CRYPTO_OK) { rc = enc_map_crypto(rc); goto done; }
    for (i = 0; i < ntags; i++) bp_hash_update(&hc, tags[i], 16);
    bp_hash_final(&hc, hash);
    if (!bp_ct_equal(hash, r->table_hash, 16)) { rc = BP_ERR_CORRUPT; goto done; }
    r->chunks = ntags;

    /* pass 2 */
    if (!enc_array_fits(r->entry_count, sizeof *r->recs) ||
        !enc_array_fits(ntags, sizeof *r->chunk_counts)) { rc = BP_ERR_NOMEM; goto done; }
    r->recs = (enc_rec *)calloc(r->entry_count != 0 ? r->entry_count : 1U, sizeof(enc_rec));
    r->chunk_counts = (bp_uint32 *)calloc(ntags, sizeof(bp_uint32));
    if (r->recs == NULL || r->chunk_counts == NULL) { rc = BP_ERR_NOMEM; goto done; }
    rc = enc_seek(r, r->table_volume, r->table_offset);
    if (rc != BP_OK) goto done;
    for (ci = 0; ci < ntags; ci++) {
        bp_uint8 extra[12];
        bp_uint32 pos = 0, end, first_rec = rec_i;
        rc = enc_read_frame(r, 1 << BP_KIND_TABLE_CHUNK, 0, &f);
        if (rc != BP_OK) goto done;
        /* the frame must be the one the end record committed to in pass 1 (a source that changes while open could differ) */
        if (memcmp(f.tag, tags[ci], 16) != 0) { rc = BP_ERR_CORRUPT; goto done; }
        bp_write_le32(extra, ci);
        bp_write_le32(extra + 4, ntags);
        bp_write_le32(extra + 8, r->revision);
        rc = enc_open(r, &f, extra, 12);
        if (rc != BP_OK) goto done;
        end = f.pt_len;
        if (ci == 0) {
            if (end < ENC_TABLE_HDR || r->plain[0] != 0x54 || r->plain[1] != 0x42 || r->plain[2] != 0x4C || r->plain[3] != 0x54 ||
                bp_read_le32(r->plain + 4) != r->entry_count) { rc = BP_ERR_CORRUPT; goto done; }
            r->total_orig = bp_read_le64(r->plain + 8);
            pos = ENC_TABLE_HDR;
        }
        while (pos < end) {
            enc_rec *rr;
            bp_uint8 *p;
            bp_uint32 nlen;
            if (rec_i >= r->entry_count || end - pos < 2U) { rc = BP_ERR_CORRUPT; goto done; }
            nlen = bp_read_le16(r->plain + pos);
            if (nlen == 0 || nlen > (r->aead == BP_SUITE_S2 ? 1024U : 65501U) || end - pos < 2U + nlen + ENC_REC_TAIL) { rc = BP_ERR_CORRUPT; goto done; }   /* S2 names are at most 1,024 bytes (section 8.1) */
            rr = &r->recs[rec_i];
            rr->e.name = (char *)malloc((size_t)nlen + 1U);
            if (rr->e.name == NULL) { rc = BP_ERR_NOMEM; goto done; }
            memcpy(rr->e.name, r->plain + pos + 2, nlen);
            rr->e.name[nlen] = '\0';
            rr->e.name_len = (bp_uint16)nlen;
            p = r->plain + pos + 2 + nlen;
            rr->e.original_size = bp_read_le64(p);
            rr->e.compressed_size = bp_read_le64(p + 8);
            rr->e.entry_type = p[16];
            rr->e.platform = p[17];
            rr->e.mtime = bp_read_le64(p + 18);
            rr->e.volume = bp_read_le16(p + 26);
            rr->e.offset = bp_read_le64(p + 28);
            rr->e.method = p[36];
            rr->frame_size = bp_read_le32(p + 37);
            rr->e.header_size = rr->frame_size > 0xFFFFUL ? (bp_uint16)0xFFFF : (bp_uint16)rr->frame_size;
            rr->e.checksum = bp_read_le32(p + 41);
            rr->e.flags = bp_read_le16(p + 45);
            rr->e.checksum_type = 1;
            memcpy(rr->commit, p + 47, 16);
            rec_i++;
            pos += 2U + nlen + ENC_REC_TAIL;
            /* the checks of the format 7 table: names, types, timestamps, sizes, and sidecars that follow their subject */
            if (!bp_archive_name_valid(rr->e.name, rr->e.name_len) ||
                !bp_archive_name_type_valid(rr->e.name, rr->e.name_len, rr->e.entry_type) ||
                (!(rr->e.flags & BP_ENTRY_FLAG_MTIME_VALID) && !bp_u64_is_zero(rr->e.mtime)) ||
                rr->e.entry_type > BP_TYPE_DIR ||
                (rr->e.entry_type == BP_TYPE_DIR && !bp_u64_is_zero(rr->e.original_size)) ||
                (bp_u64_is_zero(rr->e.original_size) && !bp_u64_is_zero(rr->e.compressed_size)) ||
                rr->e.volume >= r->count) { rc = BP_ERR_CORRUPT; goto done; }
            {
                char *nm = rr->e.name;
                rc = bp_metadata_group_record(&group, &nm, rr->e.entry_type, rr->e.platform, 0);
                if (rc != BP_OK) goto done;
            }
            r->total_comp = bp_u64_add(r->total_comp, rr->e.compressed_size);
            if (rec_i == 1) {
                if (rr->e.volume != 0 || !(rr->e.offset.hi == 0 && rr->e.offset.lo == ENC_BODY0)) { rc = BP_ERR_CORRUPT; goto done; }
            } else if (rr->e.volume < prev_vol ||
                       (rr->e.volume == prev_vol && bp_u64_cmp(rr->e.offset, prev_off) <= 0)) {
                rc = BP_ERR_CORRUPT; goto done;
            }
            prev_vol = rr->e.volume;
            prev_off = rr->e.offset;
        }
        r->chunk_counts[ci] = rec_i - first_rec;
    }
    if (rec_i != r->entry_count) rc = BP_ERR_CORRUPT;
    else {
        bp_uint64 sum = BP_UINT64_ZERO;
        for (i = 0; i < r->entry_count; i++) {
            bp_uint64 next = bp_u64_add(sum, r->recs[i].e.original_size);
            if (bp_u64_cmp(next, sum) < 0) { rc = BP_ERR_CORRUPT; break; }      /* the total would wrap past 2^64 */
            sum = next;
        }
        if (rc == BP_OK && !enc_eq64(sum, r->total_orig)) rc = BP_ERR_CORRUPT;
    }
done:
    bp_metadata_group_close(&group);
    free(tags);
    return rc;
}

static int enc_open_table(encr_t *r)
{
    int rc = enc_open_set(r);
    if (rc != BP_OK) return rc;
    return enc_read_table(r);
}

/* ---- entries -------------------------------------------------------------- */

typedef struct {
    bp_progress_fn fn;
    void          *user;
    bp_uint32      index;
    bp_uint32      count;
    bp_uint64      archive_total;
    bp_uint64      archive_done;
} enc_progress_t;

/* Fill a bp_entry_t from a table record plus the entry header's fields. */
static int enc_entry_from_header(encr_t *r, enc_rec *rec, const enc_frame *f, bp_entry_t *entry,
                                 bp_uint32 *block_size)
{
    bp_uint8 *p = r->plain;
    bp_uint32 nlen, lo, hi;
    bp_uint8 *q;
    if (f->pt_len < 27U) return BP_ERR_CORRUPT;
    nlen = bp_read_le16(p);
    if (f->pt_len != 27U + nlen || nlen != rec->e.name_len || memcmp(p + 2, rec->e.name, nlen) != 0)
        return BP_ERR_CORRUPT;
    q = p + 2 + nlen;
    if (!enc_eq64(bp_read_le64(q), rec->e.original_size) || q[8] != rec->e.method ||
        q[13] != rec->e.entry_type || q[14] != rec->e.platform || !enc_eq64(bp_read_le64(q + 15), rec->e.mtime) ||
        bp_read_le16(q + 23) != rec->e.flags)
        return BP_ERR_CORRUPT;
    *block_size = bp_read_le32(q + 9);
    if (bp_frame_body_limits(r->aead, BP_KIND_BLOCK, &lo, &hi) != BP_CRYPTO_OK) return BP_ERR_CORRUPT;
    if (!bp_u64_is_zero(rec->e.original_size) && (*block_size == 0 || *block_size > hi - 8U)) return BP_ERR_CORRUPT;
    *entry = rec->e;
    entry->name = (char *)malloc((size_t)entry->name_len + 1U);
    if (entry->name == NULL) return BP_ERR_NOMEM;
    memcpy(entry->name, rec->e.name, (size_t)entry->name_len + 1U);
    entry->block_size = *block_size;
    return BP_OK;
}

#ifdef BP_ENC_CODECS
static int enc_decode_block(bp_uint8 method, const bp_uint8 *in, bp_uint32 comp, bp_uint8 *out, bp_uint32 orig,
                            fluff_ctx_t *dfctx)
{
    int rc;
    bp_uint32 dl = orig;
    if (comp == orig) {
        memcpy(out, in, (size_t)orig);
        if (dfctx != NULL) fluff_ctx_feed_raw(dfctx, out, orig);
        return BP_OK;
    }
    if (method == BP_METHOD_BOLTLITE) return boltlite_decompress(in, comp, out, orig, NULL);
    if (method == BP_METHOD_BOLTLZ) {
        rc = bp_decompress_block(in, comp, out, &dl);
        return (rc == BP_OK && dl != orig) ? BP_ERR_CORRUPT : rc;
    }
    if (method == BP_METHOD_FLUFF) {
        rc = fluff_decompress_block_ctx(in, comp, out, &dl, dfctx);
        return (rc == BP_OK && dl != orig) ? BP_ERR_CORRUPT : rc;
    }
    return BP_ERR_CORRUPT;
}
#endif

typedef struct {
    bp_hash_ctx hc;
    int         hashing;
    bp_uint8    entry_id[16];
    bp_uint32   block_size;
} enc_entry_t;

static void enc_entry_end(enc_entry_t *st)
{
    bp_uint8 junk[16];
    if (st->hashing) bp_hash_final(&st->hc, junk);   /* wipes the context */
    st->hashing = 0;
}

/* Read and verify the entry header frame at the record's location: fills *entry (name malloc'd) with
 * the record's fields and the header's block size.  On success the commit hash has the header's tag. */
static int enc_entry_begin(encr_t *r, enc_rec *rec, enc_entry_t *st, bp_entry_t *entry)
{
    enc_frame f;
    int rc;

    memset(st, 0, sizeof *st);
    rc = enc_seek(r, rec->e.volume, rec->e.offset);
    if (rc != BP_OK) return rc;
    if (bp_u64_cmp(r->pos, r->body_end) >= 0) return BP_ERR_CORRUPT;   /* a location at the end of a body is not a structure */
    rc = enc_read_frame(r, 1 << BP_KIND_ENTRY_HEADER, 0, &f);
    if (rc != BP_OK) return rc;
    if (f.size != rec->frame_size) return BP_ERR_CORRUPT;
    if (r->entry_frames == 0xFFFFFFFFUL) return BP_ERR_CORRUPT;
    r->entry_frames++;
    rc = bp_hash_init(&st->hc, r->aead, NULL, NULL, 0, 16);
    if (rc != BP_CRYPTO_OK) return enc_map_crypto(rc);
    st->hashing = 1;
    bp_hash_update(&st->hc, f.tag, 16);
    memcpy(st->entry_id, f.nonce, 16);
    rc = enc_open(r, &f, NULL, 0);
    if (rc != BP_OK) { enc_entry_end(st); return rc; }
    rc = enc_entry_from_header(r, rec, &f, entry, &st->block_size);
    if (rc != BP_OK) { enc_entry_end(st); return rc; }
    if (!bp_archive_name_valid(entry->name, entry->name_len)) {
        free(entry->name);
        entry->name = NULL;
        enc_entry_end(st);
        return BP_ERR_CORRUPT;
    }
    return BP_OK;
}

/* Read the blocks and the trailer of an entry whose header enc_entry_begin verified.  out may be NULL
 * (verify only).  At the end the commit and the trailer are compared with the table record before the
 * payload CRC-32.  *end_vol / *end_off receive where the next structure must begin. */
static int enc_entry_data(encr_t *r, enc_rec *rec, enc_entry_t *st, const bp_entry_t *entry, bp_io_t *out,
                          enc_progress_t *wp, bp_uint16 *end_vol, bp_uint64 *end_off)
{
    enc_frame f;
    bp_uint8 extra[20], commit[16];
    bp_uint32 block_size = st->block_size, nb = 0, crc = 0;
    bp_uint64 remaining = rec->e.original_size, packed = BP_UINT64_ZERO;
    int prev_last = 0, rc = BP_OK;
    bp_uint8 *dec = NULL;
#ifdef BP_ENC_CODECS
    fluff_ctx_t *dfctx = NULL;
#endif

    if (!bp_u64_is_zero(remaining)) {
#ifdef BP_ENC_CODECS
        if (!(rec->e.method == BP_METHOD_STORED || rec->e.method == BP_METHOD_BOLTLITE ||
              rec->e.method == BP_METHOD_BOLTLZ || rec->e.method == BP_METHOD_FLUFF)) { rc = BP_ERR_UNSUPPORTED_METHOD; goto done; }
        if (rec->e.method == BP_METHOD_FLUFF) {
            dfctx = fluff_ctx_alloc();
            if (dfctx == NULL) { rc = BP_ERR_NOMEM; goto done; }
            fluff_ctx_reset_decode(dfctx);
        }
#elif defined(BP_MINI_ENCRYPTION)
        if (remaining.hi != 0) { rc = BP_ERR_OVERFLOW; goto done; }
        if (rec->e.method > BP_METHOD_BOLTLZ) { rc = BP_ERR_UNSUPPORTED_METHOD; goto done; }
#else
        if (rec->e.method != BP_METHOD_STORED) { rc = BP_ERR_UNSUPPORTED_METHOD; goto done; }
#endif
#ifndef BP_MINI_ENCRYPTION
        dec = (bp_uint8 *)malloc((size_t)block_size);
        if (dec == NULL) { rc = BP_ERR_NOMEM; goto done; }
#endif
    }

    for (;;) {
        /* a block after the data is complete is invalid; cap such a frame at the smallest */
        rc = enc_read_frame(r, ENC_KINDS_ENTRY, bp_u64_is_zero(remaining) ? 8U : block_size + 8U, &f);
        if (rc != BP_OK) goto done;
        if (r->entry_frames == 0xFFFFFFFFUL) { rc = BP_ERR_CORRUPT; goto done; }
        r->entry_frames++;
        bp_hash_update(&st->hc, f.tag, 16);
        if (f.kind == BP_KIND_BLOCK) {
            bp_uint32 orig, comp;
            const bp_uint8 *decoded = dec;
            if (prev_last || nb == 0xFFFFFFFFUL) { rc = BP_ERR_CORRUPT; goto done; }
            memcpy(extra, st->entry_id, 16);
            bp_write_le32(extra + 16, nb);
            rc = enc_open(r, &f, extra, 20);
            if (rc != BP_OK) goto done;
            if (f.pt_len < 8U) { rc = BP_ERR_CORRUPT; goto done; }
            orig = bp_read_le32(r->plain);
            comp = bp_read_le32(r->plain + 4);
            if (comp == 0 || orig == 0 || comp > orig || orig > block_size || comp != f.pt_len - 8U ||
                bp_u64_cmp(bp_u64_from_u32(orig), remaining) > 0) { rc = BP_ERR_CORRUPT; goto done; }
            remaining = bp_u64_sub(remaining, bp_u64_from_u32(orig));
            if (orig < block_size && !bp_u64_is_zero(remaining) && !f.first_in_vol && !f.last_in_vol) {
                rc = BP_ERR_CORRUPT; goto done;
            }
            packed = enc_add32(packed, f.size);
            prev_last = (f.fflags & 1) != 0;
            if (prev_last != bp_u64_is_zero(remaining)) { rc = BP_ERR_CORRUPT; goto done; }
#ifdef BP_ENC_CODECS
            rc = enc_decode_block(rec->e.method, r->plain + 8, comp, dec, orig, dfctx);
#elif defined(BP_MINI_ENCRYPTION)
            if (comp == orig) {
                decoded = r->plain + 8;
                rc = BP_OK;
            } else if (rec->e.method == BP_METHOD_STORED) {
                rc = BP_ERR_CORRUPT;
            } else {
                bp_uint32 dl = orig;
                if (dec == NULL) {
                    dec = (bp_uint8 *)malloc((size_t)block_size);
                    if (dec == NULL) { rc = BP_ERR_NOMEM; goto done; }
                }
                decoded = dec;
                rc = bp_mini_decompress_block(r->plain + 8, comp, dec, &dl, rec->e.method);
                if (rc == BP_OK && dl != orig) rc = BP_ERR_CORRUPT;
            }
#else
            if (comp != orig) rc = BP_ERR_CORRUPT;
            else { memcpy(dec, r->plain + 8, (size_t)orig); rc = BP_OK; }
#endif
            if (rc != BP_OK) goto done;
            crc = enc_crc32(crc, decoded, orig);
            if (out != NULL) {
                rc = enc_io_write(out, decoded, orig);
                if (rc != BP_OK) goto done;
            }
            nb++;
            if (wp != NULL && wp->fn != NULL) {
                bp_progress_t p;
                bp_uint64 done_bytes = bp_u64_sub(rec->e.original_size, remaining);
                memset(&p, 0, sizeof p);
                p.file_index = wp->index;
                p.file_count = wp->count;
                p.file_name = entry->name;
                p.file_orig_size = rec->e.original_size;
                p.file_bytes_done = done_bytes;
                p.archive_orig_total = wp->archive_total;
                p.archive_orig_done = bp_u64_add(wp->archive_done, done_bytes);
                if (wp->fn(&p, wp->user) != 0) { rc = BP_ERR_ABORTED; goto done; }
            }
            continue;
        }
        break;   /* the entry trailer */
    }
    memcpy(extra, st->entry_id, 16);
    bp_write_le32(extra + 16, nb);
    rc = enc_open(r, &f, extra, 20);
    if (rc != BP_OK) goto done;
    if (!bp_u64_is_zero(remaining) || (nb != 0 && !prev_last)) { rc = BP_ERR_CORRUPT; goto done; }
    bp_hash_final(&st->hc, commit);
    st->hashing = 0;
    if (!bp_ct_equal(commit, rec->commit, 16)) { rc = BP_ERR_CORRUPT; goto done; }
    if (!enc_eq64(bp_read_le64(r->plain), packed) || !enc_eq64(packed, rec->e.compressed_size) ||
        bp_read_le32(r->plain + 8) != nb || bp_read_le32(r->plain + 12) != rec->e.checksum) {
        rc = BP_ERR_CORRUPT; goto done;
    }
    if (crc != rec->e.checksum) { rc = BP_ERR_CHECKSUM; goto done; }
    enc_next_location(r, end_vol, end_off);
done:
    enc_entry_end(st);
#ifdef BP_ENC_CODECS
    if (dfctx != NULL) fluff_ctx_free(dfctx);
#endif
    free(dec);
    return rc;
}

/* Where must the entry after `rec` (or the table, after the last one) begin? */
static int enc_check_follow(encr_t *r, bp_uint32 i, bp_uint16 ev, bp_uint64 eo)
{
    bp_uint16 v;
    bp_uint64 o;
    if (i + 1 < r->entry_count) {
        v = r->recs[i + 1].e.volume;
        o = r->recs[i + 1].e.offset;
    } else {
        v = r->table_volume;
        o = r->table_offset;
    }
    if (v != ev || !enc_eq64(o, eo)) return BP_ERR_CORRUPT;
    return BP_OK;
}

/* ---- the public functions --------------------------------------------------- */

#ifdef BPR_ENCRYPTION
int bp_enc_recovery_keys(bp_keys *keys, const bp_keyparams *kp, const bp_uint8 *keyhdr,
                         bp_uint64 set_id, const bp_enc_params_t *par)
{
    bp_uint8 set8[8], verifier[16];
    int rc;
    bp_write_le64(set8, set_id);
    rc = enc_derive(keys, verifier, kp, keyhdr, set8, par->secret, par->secret_len, par->limits);
    if (rc != BP_CRYPTO_OK) return enc_map_crypto(rc);
    return bp_ct_equal(verifier, keyhdr + 32, 16) ? BP_OK : BP_ERR_PASSWORD;
}

int bp_enc_recovery_table(const bp_volume_source_t *src, const bp_enc_params_t *par,
                          bp_enc_record_fn fn, void *user, bp_enc_recovery_end *end)
{
    encr_t r;
    bp_uint32 i;
    int rc;
    memset(end, 0, sizeof *end);
    enc_init(&r, src, par);
    rc = enc_open_set(&r);
    if (rc == BP_OK) {
        end->count = r.count;
        end->offset = r.es_off;
        end->table_volume = r.table_volume;
        end->table_offset = r.table_offset;
        end->table_size = r.table_size;
        end->table_crc = r.table_crc;
        end->entry_count = r.entry_count;
        rc = enc_read_table(&r);
        end->total_original = r.total_orig;
        for (i = 0; rc == BP_OK && i < r.entry_count; i++)
            if (fn(&r.recs[i].e, r.recs[i].frame_size, r.recs[i].commit, user) != 0)
                rc = BP_ERR_NOMEM;
    }
    enc_free(&r);
    return rc;
}
#endif

int bp_enc_list_volumes(const bp_volume_source_t *src, const bp_enc_params_t *par, bp_list_fn fn, void *user_data)
{
    encr_t r;
    bp_uint32 i;
    int rc;

    if (src == NULL || src->open == NULL || fn == NULL) return BP_ERR_INVALID_ARG;
    enc_init(&r, src, par);
    rc = enc_open_table(&r);
    enc_close_io(&r);
    for (i = 0; rc == BP_OK && i < r.entry_count; i++)
        if (fn(&r.recs[i].e, user_data) != 0) rc = BP_ERR_ABORTED;
    enc_free(&r);
    return rc;
}

int bp_enc_info_volumes(const bp_volume_source_t *src, const bp_enc_params_t *par, bp_enc_info_t *info)
{
    encr_t r;
    int rc;

    if (src == NULL || src->open == NULL || info == NULL) return BP_ERR_INVALID_ARG;
    memset(info, 0, sizeof *info);
    enc_init(&r, src, par);
    rc = enc_open_table(&r);
    enc_close_io(&r);
    if (rc == BP_OK) {
        info->set_id = r.set_id;
        info->volume_count = r.count;
        info->entry_count = r.entry_count;
        info->revision = r.revision;
        info->table_chunks = r.chunks;
        info->kdf = r.kp.kdf;
        info->aead = r.kp.aead;
        info->creator_os = r.creator[0];
        info->creator_cpu = r.creator[1];
        info->creator_ver_major = r.creator[2];
        info->creator_ver_minor = r.creator[3];
        info->total_original = r.total_orig;
        info->total_compressed = r.total_comp;
        info->last_volume_size = r.last_size;
        {
            bp_uint32 k;
            for (k = 0; k < r.entry_count; k++) {
                const bp_entry_t *e = &r.recs[k].e;
                if (e->entry_type == BP_TYPE_META || e->entry_type == BP_TYPE_RSRC) info->sidecar_count++;
                if (e->entry_type == BP_TYPE_DIR) info->dir_count++;
                else if (e->method < 8) info->method_counts[e->method]++;
            }
        }
    }
    enc_free(&r);
    return rc;
}

int bp_enc_extract_volumes(const bp_volume_source_t *src, const bp_enc_params_t *par, bp_extract_fn open_fn,
                           bp_extract_done_status_fn done_fn, bp_progress_fn progress_fn, void *user_data)
{
    encr_t r;
    enc_progress_t wp;
    bp_uint32 i;
    int rc, partial = 0, subject_extracted = 0;
    bp_uint8 subject_type = 0xFF;

    if (src == NULL || src->open == NULL || open_fn == NULL || done_fn == NULL) return BP_ERR_INVALID_ARG;
    enc_init(&r, src, par);
    rc = enc_open_table(&r);
    if (rc != BP_OK) { enc_free(&r); return rc; }
    memset(&wp, 0, sizeof wp);
    wp.fn = progress_fn;
    wp.user = user_data;
    wp.count = r.entry_count;
    wp.archive_total = r.total_orig;

    /* The policy for sidecars and portable metadata is that of the format 7 extraction (archiver.c). */
    for (i = 0; i < r.entry_count; i++) {
        bp_entry_t entry;
        enc_entry_t st;
        bp_io_t *out;
        bp_uint16 ev = 0;
        bp_uint64 eo = BP_UINT64_ZERO;
        int portable;
        bp_metadata_sink_t metadata;
        bp_portable_metadata_t parsed;

        memset(&entry, 0, sizeof entry);
        rc = enc_entry_begin(&r, &r.recs[i], &st, &entry);
        if (rc != BP_OK) break;
        if (entry.entry_type == BP_TYPE_DATA || entry.entry_type == BP_TYPE_DIR || entry.entry_type == BP_TYPE_SYMLINK) {
            subject_type = entry.entry_type;
            subject_extracted = entry.entry_type == BP_TYPE_DIR;
        }
        portable = entry.entry_type == BP_TYPE_META && entry.platform == BP_META_PORTABLE;
        if (portable && (entry.original_size.hi != 0 || entry.original_size.lo > BP_META_MAX_SIZE)) {
            enc_entry_end(&st);
            free(entry.name);
            rc = BP_ERR_CORRUPT;
            break;
        }
        if (portable) bp_metadata_sink_init(&metadata);
        if (portable) {
            out = NULL;
        } else if ((entry.entry_type == BP_TYPE_RSRC || entry.entry_type == BP_TYPE_META) && !subject_extracted) {
            out = NULL;
            partial = 1;
        } else {
            out = open_fn(&entry, user_data);
        }
        if (entry.entry_type == BP_TYPE_DATA || entry.entry_type == BP_TYPE_SYMLINK) subject_extracted = out != NULL;
        wp.index = i;
        rc = enc_entry_data(&r, &r.recs[i], &st, &entry, portable ? &metadata.io : out, &wp, &ev, &eo);
        if (rc == BP_OK) rc = enc_check_follow(&r, i, ev, eo);
        if (rc != BP_OK) {
            if (out != NULL && !enc_is_dry_run(out)) (void)done_fn(&entry, out, rc, user_data);
            free(entry.name);
            break;
        }
        if (portable) {
            int prc = bp_metadata_parse(metadata.data, metadata.length, &parsed);
            if (prc == BP_ERR_CORRUPT || (parsed.supported_version && parsed.subject_type != subject_type)) {
                free(entry.name); rc = BP_ERR_CORRUPT; break;
            }
            if (prc != BP_OK) partial = 1;
            if (parsed.supported_version && subject_extracted) out = open_fn(&entry, user_data);
            else if (parsed.supported_version) partial = 1;
            if (out == NULL) partial = 1;
            else if (enc_io_write(out, metadata.data, metadata.length) != BP_OK) {
                if (!enc_is_dry_run(out)) (void)done_fn(&entry, out, BP_ERR_IO, user_data);
                free(entry.name); rc = BP_ERR_IO; break;
            }
        } else if (out == NULL && entry.entry_type != BP_TYPE_DIR) {
            partial = 1;
        }
        if (out != NULL && !enc_is_dry_run(out)) {
            int src_rc = done_fn(&entry, out, BP_OK, user_data);
            if (src_rc == BP_ERR_PARTIAL) partial = 1;
            else if (src_rc != BP_OK) { free(entry.name); rc = src_rc; break; }
        }
        wp.archive_done = bp_u64_add(wp.archive_done, entry.original_size);
        free(entry.name);
    }
    enc_free(&r);
    if (rc != BP_OK) return rc;
    return partial ? BP_ERR_PARTIAL : BP_OK;
}

int bp_enc_test_volumes(const bp_volume_source_t *src, const bp_enc_params_t *par, bp_test_fn fn, void *user_data,
                        bp_progress_fn progress_fn, void *progress_data)
{
    encr_t r;
    enc_progress_t wp;
    bp_uint32 i;
    bp_uint8 subject_type = 0xFF;
    int rc;

    if (src == NULL || src->open == NULL) return BP_ERR_INVALID_ARG;
    enc_init(&r, src, par);
    rc = enc_open_table(&r);
    if (rc != BP_OK) { enc_free(&r); return rc; }
    memset(&wp, 0, sizeof wp);
    wp.fn = progress_fn;
    wp.user = progress_data;
    wp.count = r.entry_count;
    wp.archive_total = r.total_orig;
    for (i = 0; i < r.entry_count; i++) {
        bp_entry_t entry;
        enc_entry_t st;
        int entry_rc, portable;
        bp_uint16 ev = 0;
        bp_uint64 eo = BP_UINT64_ZERO;
        bp_metadata_sink_t metadata;
        bp_portable_metadata_t parsed;

        memset(&entry, 0, sizeof entry);
        wp.index = i;
        entry_rc = enc_entry_begin(&r, &r.recs[i], &st, &entry);
        if (entry_rc == BP_OK) {
            if (entry.entry_type == BP_TYPE_DATA || entry.entry_type == BP_TYPE_DIR || entry.entry_type == BP_TYPE_SYMLINK)
                subject_type = entry.entry_type;
            if (progress_fn != NULL) {
                bp_progress_t p;
                memset(&p, 0, sizeof p);
                p.file_index = i;
                p.file_count = r.entry_count;
                p.file_name = entry.name;
                p.file_orig_size = entry.original_size;
                p.archive_orig_total = r.total_orig;
                p.archive_orig_done = wp.archive_done;
                if (progress_fn(&p, progress_data) != 0) { enc_entry_end(&st); free(entry.name); rc = BP_ERR_ABORTED; break; }
            }
            portable = entry.entry_type == BP_TYPE_META && entry.platform == BP_META_PORTABLE;
            if (portable && (entry.original_size.hi != 0 || entry.original_size.lo > BP_META_MAX_SIZE)) {
                enc_entry_end(&st);
                entry_rc = BP_ERR_CORRUPT;
            } else {
                if (portable) bp_metadata_sink_init(&metadata);
                entry_rc = enc_entry_data(&r, &r.recs[i], &st, &entry, portable ? &metadata.io : NULL, &wp, &ev, &eo);
                if (entry_rc == BP_OK) entry_rc = enc_check_follow(&r, i, ev, eo);
                if (entry_rc == BP_OK && portable) {
                    int prc = bp_metadata_parse(metadata.data, metadata.length, &parsed);
                    if (prc == BP_ERR_CORRUPT) entry_rc = prc;
                    else if (parsed.supported_version && parsed.subject_type != subject_type) entry_rc = BP_ERR_CORRUPT;
                    else if (prc != BP_OK) entry_rc = BP_ERR_PARTIAL;
                }
            }
        } else {   /* the header did not verify: report the table's view of the entry */
            entry = r.recs[i].e;
            entry.name = (char *)malloc((size_t)entry.name_len + 1U);
            if (entry.name != NULL) memcpy(entry.name, r.recs[i].e.name, (size_t)entry.name_len + 1U);
        }
        if (fn != NULL) fn(&entry, entry_rc, user_data);
        wp.archive_done = bp_u64_add(wp.archive_done, r.recs[i].e.original_size);
        free(entry.name);
        if (entry_rc != BP_OK) { rc = entry_rc; break; }
    }
    enc_free(&r);
    return rc;
}

/* ======================================================================================
 * Writing
 * ====================================================================================== */

struct bp_enc_writer {
    bp_io_t      *io;            /* the current volume's stream */
    bp_volume_sink_t sink;
    int           have_sink;
    bp_keys       keys;
    bp_keyparams  kp;
    int           aead;
    bp_uint32     nl;
    bp_uint64     set_id;
    bp_uint8      creator[4];
    bp_uint8      keyhdr[ENC_KH];
    bp_uint32     block_size;
    bp_uint8      method, level;
    bp_uint8     *src;           /* the block being compressed (compressed entries) */
    bp_uint32     src_cap;
    bp_uint8     *cbuf;          /* its compressed form */
    bp_uint32     cbuf_cap;
    void         *work;          /* BoltLite / BoltLZ work memory (sized for the larger of the two) */
    bp_uint32     work_size;
    void         *fctx, *sfctx;  /* Fluff: the entry's context (history across blocks) and one for history-free pieces */
    bp_uint32     chunk_limit;
    int           limited;       /* a volume size was given */
    bp_uint64     cap;           /* the largest body end offset (volume size - trailer) */
    bp_uint32     eov_min;
    bp_uint32     revision;      /* the revision this writer writes (0 for a new set) */
    bp_uint32     present_revision, present_chunks;   /* of the set being appended to (the budget's dead frames) */
    bp_uint32    *old_counts;    /* records per chunk of the set being appended to (boundaries kept) */
    bp_uint32     old_n;
    bp_uint16     vol;           /* the current volume's number */
    bp_uint64     pos;           /* offset of the next byte in the current volume */
    bp_uint16     loc_vol;       /* where the last frame written began */
    bp_uint64     loc_off;
    bp_uint32     frames;        /* sealed frames (the budget's count) */
    bp_uint64     bytes;         /* their stored size */
    bp_uint32     entries;
    bp_uint64     total_orig;
    bp_uint64     last_orig, last_stored;   /* the entry just added */
    bp_uint32     last_crc;                 /* CRC-32 of the entry's original bytes */
    bp_uint8     *rec;           /* the table records, back to back */
    bp_uint32     rec_len, rec_cap;
    bp_uint32    *lens;          /* length of each record */
    bp_uint32     lens_cap;
    bp_uint8     *wire;          /* the frame being written */
    bp_uint32     wire_cap;
    bp_uint8     *pt;            /* its plaintext */
    bp_uint32     pt_cap;
    bp_metadata_group_t group;   /* sidecars follow their subject (format 7 rules) */
    int           failed;
    int           finalized;
};

static int enc_w_draw(bp_uint8 *buf, bp_uint32 n)
{
    return bp_random_bytes(buf, n) == BP_CRYPTO_OK ? BP_OK : BP_ERR_ENTROPY;
}

/* The volume header and the key header of the volume whose stream is w->io. */
static int enc_w_volume_start(bp_enc_writer_t *w)
{
    bp_uint8 hdr[ENC_VH];
    int i, rc;

    memset(hdr, 0, sizeof hdr);
    hdr[0] = BP_MAGIC_0; hdr[1] = BP_MAGIC_1; hdr[2] = BP_MAGIC_2; hdr[3] = BP_MAGIC_3;
    bp_write_le16(hdr + 4, 8);
    bp_write_le64(hdr + 8, w->set_id);
    bp_write_le16(hdr + 16, w->vol);
    for (i = 0; i < 4; i++) hdr[18 + i] = w->creator[i];
    bp_write_le32(hdr + 28, enc_crc32(0, hdr, 28));
    rc = enc_io_write(w->io, hdr, ENC_VH);
    if (rc == BP_OK) rc = enc_io_write(w->io, w->keyhdr, ENC_KH);
    w->pos = bp_u64_from_u32(ENC_BODY0);
    return rc;
}

/* End the current volume (its trailer, flags last or not) and hand the stream back to the sink. */
static int enc_w_volume_end(bp_enc_writer_t *w, int last)
{
    bp_uint8 trl[ENC_VT];
    int rc;

    bp_write_le64(trl, w->set_id);
    bp_write_le16(trl + 8, w->vol);
    bp_write_le16(trl + 10, last ? ENC_FLAG_LAST : 0);
    bp_write_le32(trl + 12, 0);
    bp_write_le64(trl + 16, enc_add32(w->pos, ENC_VT));
    bp_write_le32(trl + 24, enc_crc32(0, trl, 24));
    trl[28] = 0x42; trl[29] = 0x56; trl[30] = 0x4F; trl[31] = 0x4C;
    rc = enc_io_write(w->io, trl, ENC_VT);
    if (w->have_sink) {
        int frc = 0;
        if (w->sink.finish != NULL) frc = w->sink.finish(w->sink.user, w->io, w->vol, last, rc);
        w->io = NULL;
        if (rc == BP_OK && frc != 0) rc = BP_ERR_IO;
    }
    return rc;
}

static int enc_w_advance(bp_enc_writer_t *w)
{
    int rc;
    if ((bp_uint32)w->vol + 1U >= BP_VOLUME_MAX_COUNT) return BP_ERR_OVERFLOW;
    rc = enc_w_volume_end(w, 0);
    if (rc != BP_OK) return rc;
    w->vol++;
    w->io = w->sink.create(w->sink.user, w->vol);
    if (w->io == NULL) return BP_ERR_IO;
    return enc_w_volume_start(w);
}

/* A block of `bytes` data bytes (frame size ov + bytes) is to be written: how much of it goes into the next
 * block frame?  When it does not fit the space left and at least eov_min bytes remain (or the body is empty),
 * a shorter block fills the volume exactly (draft 9, format 7 section 2.3.2); when less remains, the volume
 * ends early and the block is cut to the empty body next door only if it does not fit that either.  *bytes
 * is the number of data bytes to write now.  Only for a limited writer. */
static int enc_w_cut(bp_enc_writer_t *w, bp_uint32 ov, bp_uint32 *bytes)
{
    bp_uint64 sp = bp_u64_sub(w->cap, w->pos);
    bp_uint32 thr = w->eov_min > ov + 1U ? w->eov_min : ov + 1U;
    int fresh = w->pos.hi == 0 && w->pos.lo == ENC_BODY0;
    int rc;

    if (bp_u64_cmp(bp_u64_from_u32(ov + *bytes), sp) <= 0) return BP_OK;
    if (bp_u64_cmp(sp, bp_u64_from_u32(thr)) >= 0 || (fresh && bp_u64_cmp(sp, bp_u64_from_u32(ov + 1U)) >= 0)) {
        *bytes = sp.lo - ov;
        return BP_OK;
    }
    if (fresh || !w->have_sink) return BP_OK;   /* the placement reports a body too small for it */
    rc = enc_w_advance(w);
    if (rc != BP_OK) return rc;
    sp = bp_u64_sub(w->cap, w->pos);
    if (bp_u64_cmp(bp_u64_from_u32(ov + *bytes), sp) > 0 && bp_u64_cmp(sp, bp_u64_from_u32(ov + 1U)) >= 0) *bytes = sp.lo - ov;
    return BP_OK;
}

/* Make room for a structure of `size` bytes: start the next volume when it does not fit the current one
 * (placement rule, format 7 section 2.1); a structure that does not fit an empty body is an error. */
static int enc_w_place(bp_enc_writer_t *w, bp_uint32 size)
{
    int rc;
    if (!w->limited || bp_u64_cmp(enc_add32(w->pos, size), w->cap) <= 0) return BP_OK;
    if (!w->have_sink || (w->pos.hi == 0 && w->pos.lo == ENC_BODY0)) return BP_ERR_INVALID_ARG;   /* an empty body is too small for it */
    rc = enc_w_advance(w);
    if (rc != BP_OK) return rc;
    if (bp_u64_cmp(enc_add32(w->pos, size), w->cap) > 0) return BP_ERR_INVALID_ARG;
    return BP_OK;
}

/* The informational creator fields, detected as archiver.c does (v7_detect_creator): this build's operating system and
 * processor, and its version. */
void bp_enc_detect_creator(bp_uint8 creator[4])
{
    creator[0] = BP_OS_UNKNOWN;
    creator[1] = BP_CPU_UNKNOWN;
#ifdef BP_CREATOR_OS
    creator[0] = BP_CREATOR_OS;
#elif defined(__linux__)
    creator[0] = BP_OS_LINUX;
#elif defined(__FreeBSD__)
    creator[0] = BP_OS_FREEBSD;
#elif defined(__NetBSD__)
    creator[0] = BP_OS_NETBSD;
#elif defined(__OpenBSD__)
    creator[0] = BP_OS_OPENBSD;
#elif defined(__APPLE__)
    creator[0] = BP_OS_MACOS;
#elif defined(_WIN32) || defined(_WIN64)
    creator[0] = BP_OS_WINDOWS;
#elif defined(__OS2__) || defined(__EMX__)
    creator[0] = BP_OS_OS2;
#elif defined(__DJGPP__) || defined(__DOS__) || defined(MSDOS)
    creator[0] = BP_OS_DOS;
#endif
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__)
    creator[1] = BP_CPU_X86_64;
#elif defined(__i386__) || defined(_M_IX86) || defined(__386__)
    creator[1] = BP_CPU_X86;
#elif defined(__aarch64__)
    creator[1] = BP_CPU_ARM64;
#elif defined(__arm__)
    creator[1] = BP_CPU_ARM32;
#elif defined(__powerpc64__)
    creator[1] = BP_CPU_PPC64;
#elif defined(__powerpc__)
    creator[1] = BP_CPU_PPC32;
#elif defined(__m68k__)
    creator[1] = BP_CPU_M68K;
#elif defined(__riscv) && defined(__LP64__)
    creator[1] = BP_CPU_RISCV64;
#elif defined(__riscv)
    creator[1] = BP_CPU_RISCV32;
#elif defined(__sparc__) && defined(__arch64__)
    creator[1] = BP_CPU_SPARC64;
#elif defined(__sparc__)
    creator[1] = BP_CPU_SPARC;
#elif defined(__mips__) && defined(__LP64__)
    creator[1] = BP_CPU_MIPS64;
#elif defined(__mips__)
    creator[1] = BP_CPU_MIPS32;
#endif
#ifdef BP_VERSION_MAJOR
    creator[2] = BP_VERSION_MAJOR;
    creator[3] = BP_VERSION_MINOR;
#else
    creator[2] = 0;
    creator[3] = 0;
#endif
}

int bp_enc_last_entry(const bp_enc_writer_t *w, bp_uint64 *original, bp_uint64 *stored)
{
    if (w == NULL || original == NULL || stored == NULL) return BP_ERR_INVALID_ARG;
    *original = w->last_orig;
    *stored = w->last_stored;
    return BP_OK;
}

int bp_enc_last_crc(const bp_enc_writer_t *w, bp_uint32 *crc)
{
    if (w == NULL || crc == NULL) return BP_ERR_INVALID_ARG;
    *crc = w->last_crc;
    return BP_OK;
}

int bp_enc_create(bp_enc_writer_t **out, bp_io_t *io, const bp_enc_create_t *p)
{
    bp_enc_writer_t *w;
    bp_uint8 salt[16], verifier[16], set8[8];
    bp_uint32 lo, hi;
    int rc;

    if (out == NULL || p == NULL) return BP_ERR_INVALID_ARG;
    *out = NULL;
    if (p->sink == NULL && (io == NULL || io->write == NULL)) return BP_ERR_INVALID_ARG;
    if (p->sink != NULL && (p->sink->create == NULL)) return BP_ERR_INVALID_ARG;
    if (p->aead != BP_SUITE_S1 && p->aead != BP_SUITE_S2) return BP_ERR_UNSUPPORTED_CIPHER;
    w = (bp_enc_writer_t *)calloc(1, sizeof *w);
    if (w == NULL) return BP_ERR_NOMEM;
    w->aead = p->aead;
    w->nl = bp_suite_nonce_len(p->aead);
    memcpy(w->creator, p->creator, 4);
    if (w->creator[0] == 0 && w->creator[1] == 0 && w->creator[2] == 0 && w->creator[3] == 0) bp_enc_detect_creator(w->creator);
    memset(&w->kp, 0, sizeof w->kp);
    w->kp.kdf = p->kdf;
    w->kp.aead = (bp_uint8)p->aead;
    w->kp.norm_version = p->norm_version;
    w->kp.lanes = p->lanes;
    w->kp.m_cost_kib = p->m_cost_kib;
    w->kp.t_cost = p->t_cost;
    if (p->salt != NULL) memcpy(salt, p->salt, 16);
    else { rc = enc_w_draw(salt, 16); if (rc != BP_OK) { free(w); return rc; } }
    memcpy(w->kp.salt, salt, 16);
    rc = bp_keyparams_check(&w->kp, NULL);
    if (rc == BP_CRYPTO_E_UNSUPPORTED || rc == BP_CRYPTO_E_LIMIT) { free(w); return BP_ERR_UNSUPPORTED_CIPHER; }
    if (rc != BP_CRYPTO_OK) { free(w); return BP_ERR_INVALID_ARG; }
    w->set_id = p->set_id;
    while (bp_u64_is_zero(w->set_id)) {
        bp_uint8 b[8];
        rc = enc_w_draw(b, 8);
        if (rc != BP_OK) { free(w); return rc; }
        w->set_id = bp_read_le64(b);
    }
    bp_write_le64(set8, w->set_id);
    rc = bp_keys_derive(&w->keys, verifier, &w->kp, set8, p->secret, p->secret_len, NULL);
    if (rc != BP_CRYPTO_OK) { free(w); return rc == BP_CRYPTO_E_ARG ? BP_ERR_INVALID_ARG : enc_map_crypto(rc); }
    /* block size: at most what the suite allows */
    if (bp_frame_body_limits(w->aead, BP_KIND_BLOCK, &lo, &hi) != BP_CRYPTO_OK) { free(w); return BP_ERR_INVALID_ARG; }
    w->block_size = p->block_size != 0 ? p->block_size : (hi - 8U < 32768U ? hi - 8U : 32768U);
    if (w->block_size > hi - 8U) { free(w); return BP_ERR_INVALID_ARG; }
    if (bp_frame_body_limits(w->aead, BP_KIND_TABLE_CHUNK, &lo, &hi) != BP_CRYPTO_OK) { free(w); return BP_ERR_INVALID_ARG; }
    w->chunk_limit = p->chunk_limit != 0 ? p->chunk_limit : hi;
    if (w->chunk_limit > hi || w->chunk_limit <= ENC_TABLE_HDR) { free(w); return BP_ERR_INVALID_ARG; }   /* room for the header and a record */
    w->eov_min = p->eov_min != 0 ? p->eov_min : 512U;
    if (p->sink != NULL) {
        w->sink = *p->sink;
        w->have_sink = 1;
        if (!bp_u64_is_zero(p->volume_size)) {
            if (bp_u64_cmp(p->volume_size, bp_u64_from_u32(ENC_BODY0 + ENC_VT + 1)) < 0) { free(w); return BP_ERR_INVALID_ARG; }
            w->limited = 1;
            w->cap = bp_u64_sub(p->volume_size, bp_u64_from_u32(ENC_VT));
        }
    }
    (void)bp_keyparams_pack32(&w->kp, w->keyhdr);
    memcpy(w->keyhdr + 32, verifier, 16);
    bp_write_le32(w->keyhdr + 48, enc_crc32(0, w->keyhdr, 48));
    w->vol = 0;
    w->io = w->have_sink ? w->sink.create(w->sink.user, 0) : io;
    if (w->io == NULL) { bp_wipe(&w->keys, (bp_uint32)sizeof w->keys); free(w); return BP_ERR_IO; }
    rc = enc_w_volume_start(w);
    if (rc != BP_OK) {
        if (w->have_sink && w->sink.finish != NULL) w->sink.finish(w->sink.user, w->io, 0, 0, rc);
        bp_wipe(&w->keys, (bp_uint32)sizeof w->keys);
        free(w);
        return rc;
    }
    *out = w;
    return BP_OK;
}

void bp_enc_close(bp_enc_writer_t *w)
{
    if (w == NULL) return;
    if (w->have_sink && w->io != NULL && !w->finalized && w->sink.finish != NULL)
        w->sink.finish(w->sink.user, w->io, w->vol, 0, BP_ERR_ABORTED);   /* the set is abandoned */
    bp_wipe(&w->keys, (bp_uint32)sizeof w->keys);
    bp_metadata_group_close(&w->group);
    free(w->rec);
    free(w->lens);
    free(w->old_counts);
    free(w->src);
    free(w->cbuf);
    free(w->work);
#ifdef BP_ENC_CODECS
    if (w->fctx != NULL) fluff_ctx_free((fluff_ctx_t *)w->fctx);
    if (w->sfctx != NULL) fluff_ctx_free((fluff_ctx_t *)w->sfctx);
#endif
    free(w->wire);
#ifndef BP_MINI_ENCRYPTION
    free(w->pt);
#endif
    free(w);
}

int bp_enc_set_block_size(bp_enc_writer_t *w, bp_uint32 block_size)
{
    bp_uint32 lo, hi;
    if (w == NULL || block_size == 0) return BP_ERR_INVALID_ARG;
    if (bp_frame_body_limits(w->aead, BP_KIND_BLOCK, &lo, &hi) != BP_CRYPTO_OK || block_size > hi - 8U) return BP_ERR_INVALID_ARG;
    w->block_size = block_size;
    return BP_OK;
}

int bp_enc_set_method(bp_enc_writer_t *w, bp_uint8 method, bp_uint8 level)
{
    if (w == NULL) return BP_ERR_INVALID_ARG;
    if (method == BP_METHOD_STORED) { w->method = method; w->level = 0; return BP_OK; }
#ifdef BP_ENC_CODECS
    if (method == BP_METHOD_BOLTLITE || method == BP_METHOD_BOLTLZ) { w->method = method; w->level = level; return BP_OK; }
    if (method == BP_METHOD_FLUFF) {
        if (level > 9) return BP_ERR_INVALID_ARG;              /* Fluff levels are 1 to 9; 0 means the default */
        w->method = method; w->level = level; return BP_OK;
    }
#elif defined(BP_MINI_ENCRYPTION)
    if (method == BP_METHOD_BOLTLITE
#if !defined(SIZEOF_INT) || SIZEOF_INT >= 4
        || method == BP_METHOD_BOLTLZ
#endif
    ) {
        w->method = method;
        return BP_OK;
    }
#endif
    (void)level;
    return BP_ERR_UNSUPPORTED_METHOD;
}

static int enc_w_reserve_plain(bp_enc_writer_t *w, bp_uint32 need)
{
#ifdef BP_MINI_ENCRYPTION
    int rc = enc_reserve(&w->wire, &w->wire_cap, need + bp_frame_overhead(w->aead));
    if (rc == BP_OK) w->pt = w->wire + 8U + w->nl;
    return rc;
#else
    return enc_reserve(&w->pt, &w->pt_cap, need);
#endif
}

/* Seal the plaintext in w->pt (pt_len bytes) as one frame, place it, write it; return its tag and nonce.
 * w->loc_vol / w->loc_off say where it began. */
static int enc_w_frame(bp_enc_writer_t *w, int kind, int fflags, const bp_uint8 *extra, bp_uint32 extra_len,
                       bp_uint32 pt_len, bp_uint8 tag_out[16], bp_uint8 *nonce_out)
{
    bp_uint8 env[8];
    bp_uint32 ln = w->nl + pt_len + 16U, size = 8U + ln + 4U;
    bp_budget_use use;
    int rc;

    use.frames = w->frames;
    use.bytes = w->bytes;
    use.revision = w->present_revision;
    use.table_chunks = w->present_chunks;
    if (w->frames == 0xFFFFFFFFUL) return BP_ERR_KEY_BUDGET;      /* the count is 32 bits; stay one short of the S1 limit of 2^32 */
    rc = bp_budget_ok(w->aead, &use, 1, size);
    if (rc != 1) return rc == 0 ? BP_ERR_KEY_BUDGET : enc_map_crypto(rc);
    rc = enc_w_place(w, size);
    if (rc != BP_OK) return rc;
#ifndef BP_MINI_ENCRYPTION
    rc = enc_reserve(&w->wire, &w->wire_cap, size);
    if (rc != BP_OK) return rc;
#else
    if (size > w->wire_cap) return BP_ERR_INVALID_ARG;
#endif
    env[0] = (bp_uint8)kind; env[1] = (bp_uint8)fflags; env[2] = 0; env[3] = 0;
    bp_write_le32(env + 4, ln);
    memcpy(w->wire, env, 8);
    rc = bp_frame_seal(&w->keys, env, extra, extra_len, w->pt, pt_len, w->wire + 8, w->wire + 8 + w->nl,
                       w->wire + 8 + w->nl + pt_len);
    if (rc != BP_CRYPTO_OK) return rc == BP_CRYPTO_E_ENTROPY ? BP_ERR_ENTROPY : enc_map_crypto(rc);
    bp_write_le32(w->wire + 8 + ln, enc_crc32(0, w->wire, 8 + ln));
    memcpy(tag_out, w->wire + 8 + w->nl + pt_len, 16);
    if (nonce_out != NULL) memcpy(nonce_out, w->wire + 8, w->nl);
    w->loc_vol = w->vol;
    w->loc_off = w->pos;
    rc = enc_io_write(w->io, w->wire, size);
    if (rc != BP_OK) return rc;
    w->pos = enc_add32(w->pos, size);
    w->frames++;
    w->bytes = enc_add32(w->bytes, size);
    return BP_OK;
}

#if defined(BP_ENC_CODECS) || defined(BP_MINI_ENCRYPTION)
/* Compress, seal and write the blocks of one entry (method != stored).  Blocks are independent, so a block
 * that does not fit the space left in the volume is cut: a raw piece fills the volume, the rest of the bytes
 * begins the next block (which may again be a full block). */
static int enc_w_compressed_blocks(bp_enc_writer_t *w, bp_io_t *file_io, bp_uint64 file_size, const bp_uint8 *entry_id,
                                   bp_hash_ctx *hc, bp_uint32 *nb, bp_uint64 *comp, bp_uint32 *crc)
{
    bp_uint32 bs = w->block_size, ov = 8U + w->nl + 8U + 16U + 4U, carry = 0, bound;
    bp_uint64 unread = file_size;
    bp_uint8 extra[20], tag[16];
    bp_uint8 *source;
    int rc;

    bound = bs + bs / 8U + 16U;
#ifdef BP_ENC_CODECS
    if (w->method == BP_METHOD_BOLTLZ) bound = boltlz_compress_bound(bs);
#endif
    if (bound < bs) bound = bs;
#ifdef BP_MINI_ENCRYPTION
    if (!w->limited) {
        /* A block cannot carry unconsumed bytes across volumes here. */
        source = w->pt + 8;
        rc = BP_OK;
    } else
#endif
    {
        rc = enc_reserve(&w->src, &w->src_cap, bs);
        source = w->src;
    }
    if (rc == BP_OK) rc = enc_reserve(&w->cbuf, &w->cbuf_cap, bound);
#ifdef BP_ENC_CODECS
    if (rc == BP_OK) {
        /* sized for the larger codec and for this BoltLite level; grown when a later entry needs more */
        bp_uint32 a = (bp_uint32)bp_compress_work_size(), b = boltlite_level_work_size(w->method == BP_METHOD_BOLTLITE ? w->level : 0), need;

        need = a > b ? a : b;
        if (w->work == NULL || w->work_size < need) {
            free(w->work);
            w->work = malloc((size_t)need);
            w->work_size = w->work ? need : 0;
            if (w->work == NULL) rc = BP_ERR_NOMEM;
        }
    }
#endif
    if (rc != BP_OK) return rc;
    while (!bp_u64_is_zero(unread) || carry != 0) {
        bp_uint32 take = bs - carry, n, clen, piece;
        const bp_uint8 *data;
        long got;
        if (unread.hi == 0 && unread.lo < take) take = unread.lo;   /* a file of 4 GiB or more has far more than a block left */
        if (take != 0) {
            got = file_io->read(file_io->handle, source + carry, take);
            if (got != (long)take) return BP_ERR_IO;
            *crc = enc_crc32(*crc, source + carry, take);
            unread = bp_u64_sub(unread, bp_u64_from_u32(take));
        }
        n = carry + take;
        carry = 0;
#ifdef BP_MINI_ENCRYPTION
        clen = w->cbuf_cap;
        rc = bp_mini_compress_block(source, n, w->cbuf, &clen, w->method);
        if (rc != BP_OK) return rc;
#else
        if (w->method == BP_METHOD_BOLTLITE) {
            clen = boltlite_compress_level(source, n, w->cbuf, w->work, w->level);
            if (clen == 0) clen = n;
        } else {
            clen = w->cbuf_cap;
            rc = bp_compress_block_work(source, n, w->cbuf, &clen, w->work, w->level);
            if (rc != BP_OK) return rc;
        }
#endif
        if (clen >= n - n / 100U) { data = source; clen = n; }   /* saves less than 1%: stored raw */
        else data = w->cbuf;
        piece = n;
        if (w->limited) {
            bp_uint32 want = clen;
            rc = enc_w_cut(w, ov, &want);
            if (rc != BP_OK) return rc;
            if (want < clen) {
                /* cut: a raw piece fills the volume exactly; the rest begins the next block */
                piece = want;
                data = source;
                clen = piece;
                carry = n - piece;
            }
        }
        bp_write_le32(w->pt, piece);
        bp_write_le32(w->pt + 4, clen);
        if (data != w->pt + 8) memcpy(w->pt + 8, data, (size_t)clen);
        memcpy(extra, entry_id, 16);
        bp_write_le32(extra + 16, *nb);
        rc = enc_w_frame(w, BP_KIND_BLOCK, (bp_u64_is_zero(unread) && carry == 0) ? 1 : 0, extra, 20, 8U + clen, tag, NULL);
        if (rc != BP_OK) return rc;
        bp_hash_update(hc, tag, 16);
        *comp = enc_add32(*comp, ov + clen);
        (*nb)++;
        if (carry != 0) memmove(source, source + piece, (size_t)carry);
    }
    return BP_OK;
}

#ifdef BP_ENC_CODECS
/* One block frame: orig_len original bytes in data (clen bytes, raw when clen == orig_len). */
static int enc_w_put_block(bp_enc_writer_t *w, const bp_uint8 *data, bp_uint32 orig_len, bp_uint32 clen, int last,
                           const bp_uint8 *entry_id, bp_hash_ctx *hc, bp_uint32 *nb, bp_uint64 *comp)
{
    bp_uint32 ov = 8U + w->nl + 8U + 16U + 4U;
    bp_uint8 extra[20], tag[16];
    int rc;
    bp_write_le32(w->pt, orig_len);
    bp_write_le32(w->pt + 4, clen);
    memcpy(w->pt + 8, data, (size_t)clen);
    memcpy(extra, entry_id, 16);
    bp_write_le32(extra + 16, *nb);
    rc = enc_w_frame(w, BP_KIND_BLOCK, last ? 1 : 0, extra, 20, 8U + clen, tag, NULL);
    if (rc != BP_OK) return rc;
    bp_hash_update(hc, tag, 16);
    *comp = enc_add32(*comp, ov + clen);
    (*nb)++;
    return BP_OK;
}

/* Fluff.  The entry's context remembers the bytes of every earlier block (a 256 KB window), so each block is
 * compressed once, whole, by that context, and a block that is stored raw is still taken into the window
 * (the reader feeds raw blocks to its window).  A block that does not fit the space left in the volume cannot
 * be cut the way the other codecs' blocks are, because the context has already taken all of it in and must not
 * see its remainder again: a raw piece fills the volume, and the rest of that block becomes blocks of its own in
 * the next volume, compressed without history (as format 7 does), never merged with what follows. */
static int enc_w_fluff_blocks(bp_enc_writer_t *w, bp_io_t *file_io, bp_uint64 file_size, const bp_uint8 *entry_id,
                              bp_hash_ctx *hc, bp_uint32 *nb, bp_uint64 *comp, bp_uint32 *crc)
{
    bp_uint32 bs = w->block_size, ov = 8U + w->nl + 8U + 16U + 4U, bound = fluff_compress_bound(bs);
    bp_uint64 unread = file_size;
    int level = w->level != 0 ? (int)w->level : ENC_FLUFF_DEFAULT_LEVEL, rc;

    if (bound < bs) bound = bs;
    rc = enc_reserve(&w->src, &w->src_cap, bs);
    if (rc == BP_OK) rc = enc_reserve(&w->cbuf, &w->cbuf_cap, bound);
    if (rc != BP_OK) return rc;
    if (w->fctx == NULL && (w->fctx = fluff_ctx_alloc()) == NULL) return BP_ERR_NOMEM;
    fluff_ctx_reset_level((fluff_ctx_t *)w->fctx, level);
    while (!bp_u64_is_zero(unread)) {
        bp_uint32 n = (unread.hi != 0 || unread.lo > bs) ? bs : unread.lo, dl = 0, clen, off = 0, rest;
        const bp_uint8 *data;
        long got = file_io->read(file_io->handle, w->src, n);
        if (got != (long)n) return BP_ERR_IO;
        *crc = enc_crc32(*crc, w->src, n);
        unread = bp_u64_sub(unread, bp_u64_from_u32(n));
        rc = fluff_compress_block_ctx(w->src, n, w->cbuf, &dl, (fluff_ctx_t *)w->fctx);
        if (rc != BP_OK) return rc;
        clen = dl;
        if (clen >= n - n / 100U) { data = w->src; clen = n; }   /* saves less than 1%: stored raw */
        else data = w->cbuf;
        rest = n;
        for (;;) {
            bp_uint32 piece = rest;
            if (w->limited) {
                bp_uint32 want = clen;
                rc = enc_w_cut(w, ov, &want);
                if (rc != BP_OK) return rc;
                if (want < clen) { piece = want; data = w->src + off; clen = piece; }   /* a raw piece fills the volume */
            }
            rc = enc_w_put_block(w, data, piece, clen, bp_u64_is_zero(unread) && piece == rest, entry_id, hc, nb, comp);
            if (rc != BP_OK) return rc;
            rest -= piece;
            off += piece;
            if (rest == 0) break;
            /* the rest of the block, on its own and without history */
            if (w->sfctx == NULL && (w->sfctx = fluff_ctx_alloc()) == NULL) return BP_ERR_NOMEM;
            fluff_ctx_reset_level((fluff_ctx_t *)w->sfctx, level);
            dl = 0;
            rc = fluff_compress_block_ctx(w->src + off, rest, w->cbuf, &dl, (fluff_ctx_t *)w->sfctx);
            if (rc != BP_OK) return rc;
            clen = dl;
            if (clen >= rest - rest / 100U) { data = w->src + off; clen = rest; }
            else data = w->cbuf;
        }
    }
    return BP_OK;
}
#endif
#else
static int enc_w_compressed_blocks(bp_enc_writer_t *w, bp_io_t *file_io, bp_uint64 file_size, const bp_uint8 *entry_id,
                                   bp_hash_ctx *hc, bp_uint32 *nb, bp_uint64 *comp, bp_uint32 *crc)
{
    (void)w; (void)file_io; (void)file_size; (void)entry_id; (void)hc; (void)nb; (void)comp; (void)crc;
    return BP_ERR_UNSUPPORTED_METHOD;
}
#endif

int bp_enc_add_entry(bp_enc_writer_t *w, const char *name, bp_uint8 entry_type, bp_uint8 platform,
                     bp_io_t *file_io, bp_uint64 file_size, bp_uint64 mtime, bp_uint16 flags)
{
    bp_uint8 tag[16], commit[16], entry_id[16], extra[20], nonce[24];
    bp_uint32 nlen, hdr_pt, lo, hi, bs, nb = 0, crc = 0, hsize, i, ov;
    bp_uint64 remaining = file_size, comp = BP_UINT64_ZERO, loc;
    bp_uint16 loc_vol;
    bp_hash_ctx hc;
    bp_uint8 *rec;
    int rc;

    if (w == NULL || name == NULL || w->failed || w->finalized) return BP_ERR_INVALID_ARG;
    bs = w->block_size;
    nlen = (bp_uint32)strlen(name);
    if (nlen == 0 || nlen > 65501U || !bp_archive_name_valid(name, nlen)) return BP_ERR_INVALID_ARG;
    if (bp_frame_body_limits(w->aead, BP_KIND_ENTRY_HEADER, &lo, &hi) != BP_CRYPTO_OK || 27U + nlen > hi) return BP_ERR_NAME_TOO_LONG;
    if (!bp_u64_is_zero(file_size) && (file_io == NULL || file_io->read == NULL)) return BP_ERR_INVALID_ARG;
    if (w->entries == 0xFFFFFFFFUL) return BP_ERR_OVERFLOW;
#ifdef BP_MINI_ENCRYPTION
    if (!enc_array_fits(w->entries + 1U, sizeof(enc_rec))) return BP_ERR_NOMEM;
#endif
    /* the rules of the format 7 writer: names and types, timestamps, directories without data, sidecars after their subject */
    if (entry_type > BP_TYPE_DIR || !bp_archive_name_type_valid(name, nlen, entry_type) ||
        (!(flags & BP_ENTRY_FLAG_MTIME_VALID) && !bp_u64_is_zero(mtime)) ||
        (entry_type == BP_TYPE_DIR && !bp_u64_is_zero(file_size)))
        return BP_ERR_INVALID_ARG;
    {
        char *copy = (char *)malloc((size_t)nlen + 1U);
        if (copy == NULL) return BP_ERR_NOMEM;
        memcpy(copy, name, (size_t)nlen + 1U);
        rc = bp_metadata_group_record(&w->group, &copy, entry_type, platform, 1);
        free(copy);     /* NULL when the group tracker took it */
        if (rc != BP_OK) { w->failed = 1; return rc == BP_ERR_CORRUPT ? BP_ERR_INVALID_ARG : rc; }
    }
    w->failed = 1;   /* cleared on success */
    ov = 8U + w->nl + 8U + 16U + 4U;   /* the frame size of a block minus its data */

    /* the header frame */
    hdr_pt = 27U + nlen;
    rc = enc_w_reserve_plain(w, hdr_pt > 8U + bs ? hdr_pt : 8U + bs);
    if (rc != BP_OK) return rc;
    bp_write_le16(w->pt, (bp_uint16)nlen);
    memcpy(w->pt + 2, name, nlen);
    bp_write_le64(w->pt + 2 + nlen, file_size);
    w->pt[10 + nlen] = w->method;
    bp_write_le32(w->pt + 11 + nlen, bp_u64_is_zero(file_size) ? 0U : bs);
    w->pt[15 + nlen] = entry_type;
    w->pt[16 + nlen] = platform;
    bp_write_le64(w->pt + 17 + nlen, mtime);
    bp_write_le16(w->pt + 25 + nlen, flags);
    rc = enc_w_frame(w, BP_KIND_ENTRY_HEADER, 0, NULL, 0, hdr_pt, tag, nonce);
    if (rc != BP_OK) return rc;
    loc_vol = w->loc_vol;
    loc = w->loc_off;
    hsize = 8U + w->nl + hdr_pt + 16U + 4U;
    memcpy(entry_id, nonce, 16);
    rc = bp_hash_init(&hc, w->aead, NULL, NULL, 0, 16);
    if (rc != BP_CRYPTO_OK) return enc_map_crypto(rc);
    bp_hash_update(&hc, tag, 16);

    if (w->method != BP_METHOD_STORED) {
#ifdef BP_ENC_CODECS
        if (w->method == BP_METHOD_FLUFF) rc = enc_w_fluff_blocks(w, file_io, file_size, entry_id, &hc, &nb, &comp, &crc);
        else
#endif
        rc = enc_w_compressed_blocks(w, file_io, file_size, entry_id, &hc, &nb, &comp, &crc);
        if (rc != BP_OK) { bp_hash_final(&hc, commit); return rc; }
        remaining = bp_u64_from_u32(0);
    }
    while (!bp_u64_is_zero(remaining)) {
        bp_uint32 n = (remaining.hi != 0 || remaining.lo > bs) ? bs : remaining.lo;
        long got;
        if (w->limited) {
            rc = enc_w_cut(w, ov, &n);   /* a block that does not fit the space left is cut */
            if (rc != BP_OK) { bp_hash_final(&hc, commit); return rc; }
        }
        remaining = bp_u64_sub(remaining, bp_u64_from_u32(n));
        got = file_io->read(file_io->handle, w->pt + 8, n);
        if (got != (long)n) { bp_hash_final(&hc, commit); return BP_ERR_IO; }
        crc = enc_crc32(crc, w->pt + 8, n);
        bp_write_le32(w->pt, n);
        bp_write_le32(w->pt + 4, n);
        memcpy(extra, entry_id, 16);
        bp_write_le32(extra + 16, nb);
        rc = enc_w_frame(w, BP_KIND_BLOCK, bp_u64_is_zero(remaining) ? 1 : 0, extra, 20, 8U + n, tag, NULL);
        if (rc != BP_OK) { bp_hash_final(&hc, commit); return rc; }
        bp_hash_update(&hc, tag, 16);
        comp = enc_add32(comp, ov + n);
        nb++;
    }
    bp_write_le64(w->pt, comp);
    bp_write_le32(w->pt + 8, nb);
    bp_write_le32(w->pt + 12, crc);
    memcpy(extra, entry_id, 16);
    bp_write_le32(extra + 16, nb);
    rc = enc_w_frame(w, BP_KIND_ENTRY_TRAILER, 0, extra, 20, 16, tag, NULL);
    if (rc != BP_OK) { bp_hash_final(&hc, commit); return rc; }
    bp_hash_update(&hc, tag, 16);
    bp_hash_final(&hc, commit);

    /* the table record */
    {
        bp_uint32 rl = 2U + nlen + ENC_REC_TAIL;
        if (w->rec_len + rl < w->rec_len) return BP_ERR_OVERFLOW;
        if (w->rec_len + rl > w->rec_cap) {
            bp_uint32 nc = w->rec_cap == 0 ? 4096U : w->rec_cap;
            bp_uint8 *nr;
            if (!enc_array_fits(w->rec_len + rl, 1U)) return BP_ERR_NOMEM;
            while (nc < w->rec_len + rl) { if (nc > 0x7FFFFFFFUL) return BP_ERR_NOMEM; nc *= 2U; }
            if (!enc_array_fits(nc, 1U)) nc = w->rec_len + rl;
            nr = (bp_uint8 *)realloc(w->rec, (size_t)nc);
            if (nr == NULL) return BP_ERR_NOMEM;
            w->rec = nr;
            w->rec_cap = nc;
        }
        if (w->entries >= w->lens_cap) {
            bp_uint32 nc = w->lens_cap == 0 ? 64U : w->lens_cap * 2U;
            bp_uint32 *nl2;
            if (nc <= w->entries || !enc_array_fits(nc, sizeof *nl2)) return BP_ERR_NOMEM;
            nl2 = (bp_uint32 *)realloc(w->lens, (size_t)nc * sizeof *nl2);
            if (nl2 == NULL) return BP_ERR_NOMEM;
            w->lens = nl2;
            w->lens_cap = nc;
        }
        rec = w->rec + w->rec_len;
        bp_write_le16(rec, (bp_uint16)nlen);
        memcpy(rec + 2, name, nlen);
        i = 2U + nlen;
        bp_write_le64(rec + i, file_size);
        bp_write_le64(rec + i + 8, comp);
        rec[i + 16] = entry_type;
        rec[i + 17] = platform;
        bp_write_le64(rec + i + 18, mtime);
        bp_write_le16(rec + i + 26, loc_vol);
        bp_write_le64(rec + i + 28, loc);
        rec[i + 36] = w->method;
        bp_write_le32(rec + i + 37, hsize);
        bp_write_le32(rec + i + 41, crc);
        bp_write_le16(rec + i + 45, flags);
        memcpy(rec + i + 47, commit, 16);
        w->lens[w->entries] = rl;
        w->rec_len += rl;
    }
    w->entries++;
    w->total_orig = bp_u64_add(w->total_orig, file_size);
    w->last_orig = file_size;
    w->last_crc = crc;
    w->last_stored = enc_add32(comp, hsize + ov + 8U);   /* header frame + blocks + trailer frame (a block's overhead ov plus 8 is a trailer frame) */
    w->failed = 0;
    return BP_OK;
}

int bp_enc_finalize(bp_enc_writer_t *w)
{
    bp_uint32 nchunks = 1, i, ci, rec_i = 0, off = 0, *counts = NULL, climit;
    bp_uint8 (*tags)[16] = NULL;
    bp_uint8 thash[16], end[104], endrec[ENC_ENDREC], env5[8], extra[64], tag[16], nonce[24];
    bp_uint32 table_crc = 0, es_size;
    bp_uint64 stored = BP_UINT64_ZERO, first_off = BP_UINT64_ZERO;
    bp_uint16 first_vol = 0;
    bp_hash_ctx hc;
    int rc;

    if (w == NULL || w->failed || w->finalized) return BP_ERR_INVALID_ARG;
    w->failed = 1;
#ifdef BP_MINI_ENCRYPTION
    free(w->src);
    free(w->cbuf);
    w->src = w->cbuf = NULL;
#endif
    /* A table chunk frame must fit an empty volume body (it is one structure), so with a volume size the chunks are packed to the
     * smaller of the suite's limit and the space a body has for a frame's plaintext. */
    climit = w->chunk_limit;
    if (w->limited) {
        bp_uint64 body = bp_u64_sub(w->cap, bp_u64_from_u32(ENC_BODY0));
        bp_uint32 ovh = 8U + w->nl + 16U + 4U;
        if (body.hi == 0 && body.lo > ovh && body.lo - ovh < climit) climit = body.lo - ovh;
    }
    if (climit <= ENC_TABLE_HDR) return BP_ERR_INVALID_ARG;     /* a volume too small to hold the table header and a record */
    /* the chunks: a record never splits, chunk 0 carries the 16-byte header; the chunks of a set being appended to
     * keep their records, and the new records go into the last chunk if they fit or into new ones (draft 6) */
    if (w->entries >= 0xFFFFFFFFUL - w->old_n ||
        !enc_array_fits(w->old_n + w->entries + 1U, sizeof *counts)) return BP_ERR_NOMEM;
    counts = (bp_uint32 *)calloc((size_t)(w->old_n + w->entries + 1U), sizeof *counts);
    if (counts == NULL) return BP_ERR_NOMEM;
    {
        bp_uint32 sizes_last = ENC_TABLE_HDR, ri = 0;
        nchunks = 1;
        if (w->old_n != 0) {
            nchunks = w->old_n;
            for (ci = 0; ci < w->old_n; ci++) {
                bp_uint32 sz = ci == 0 ? ENC_TABLE_HDR : 0;
                for (i = 0; i < w->old_counts[ci]; i++) sz += w->lens[ri++];
                if (sz > climit) { free(counts); return BP_ERR_INVALID_ARG; }   /* an old chunk must fit the limit it is rewritten under */
                counts[ci] = w->old_counts[ci];
                sizes_last = sz;
            }
        }
        for (; ri < w->entries; ri++) {
            if (w->lens[ri] > climit) { free(counts); return BP_ERR_OVERFLOW; }
            if (sizes_last + w->lens[ri] > climit) { nchunks++; sizes_last = 0; }
            sizes_last += w->lens[ri];
            counts[nchunks - 1]++;
        }
    }
    if (!enc_array_fits(nchunks, sizeof *tags)) { free(counts); return BP_ERR_NOMEM; }
    tags = (bp_uint8 (*)[16])malloc((size_t)nchunks * sizeof *tags);
    if (tags == NULL) { free(counts); return BP_ERR_NOMEM; }
    rc = enc_w_reserve_plain(w, climit);
    if (rc != BP_OK) { free(tags); free(counts); return rc; }
    for (ci = 0; ci < nchunks; ci++) {
        bp_uint32 len = 0;
        if (ci == 0) {
            w->pt[0] = 0x54; w->pt[1] = 0x42; w->pt[2] = 0x4C; w->pt[3] = 0x54;
            bp_write_le32(w->pt + 4, w->entries);
            bp_write_le64(w->pt + 8, w->total_orig);
            len = ENC_TABLE_HDR;
        }
        for (i = 0; i < counts[ci]; i++) {
            memcpy(w->pt + len, w->rec + off, w->lens[rec_i]);
            len += w->lens[rec_i];
            off += w->lens[rec_i];
            rec_i++;
        }
        bp_write_le32(extra, ci);
        bp_write_le32(extra + 4, nchunks);
        bp_write_le32(extra + 8, w->revision);
        rc = enc_w_frame(w, BP_KIND_TABLE_CHUNK, 0, extra, 12, len, tags[ci], NULL);
        if (rc != BP_OK) { free(tags); free(counts); return rc; }
        if (ci == 0) { first_vol = w->loc_vol; first_off = w->loc_off; }
        table_crc = enc_crc32(table_crc, w->wire, 8U + w->nl + len + 16U + 4U);
        stored = enc_add32(stored, 8U + w->nl + len + 16U + 4U);
    }
    free(counts);
    if (rec_i != w->entries) { free(tags); return BP_ERR_CORRUPT; }
    rc = bp_hash_init(&hc, w->aead, NULL, NULL, 0, 16);
    if (rc != BP_CRYPTO_OK) { free(tags); return enc_map_crypto(rc); }
    for (i = 0; i < nchunks; i++) bp_hash_update(&hc, tags[i], 16);
    bp_hash_final(&hc, thash);
    free(tags);

    /* the end structure is one structure: place it, then the volume count is known */
    es_size = w->nl + 32U + ENC_ENDREC;
    {
        bp_budget_use use;
        use.frames = w->frames; use.bytes = w->bytes; use.revision = w->present_revision; use.table_chunks = w->present_chunks;
        rc = bp_budget_ok(w->aead, &use, 1, es_size);
        if (rc != 1) return rc == 0 ? BP_ERR_KEY_BUDGET : enc_map_crypto(rc);
    }
    rc = enc_w_place(w, es_size);
    if (rc != BP_OK) return rc;
    bp_write_le64(endrec, w->set_id);
    bp_write_le16(endrec + 8, (bp_uint16)(w->vol + 1U));
    bp_write_le16(endrec + 10, first_vol);
    bp_write_le32(endrec + 12, table_crc);
    bp_write_le64(endrec + 16, first_off);
    bp_write_le64(endrec + 24, stored);
    bp_write_le32(endrec + 32, w->entries);
    bp_write_le32(endrec + 36, w->revision);
    bp_write_le32(endrec + 40, enc_crc32(0, endrec, 40));
    endrec[44] = 0x54; endrec[45] = 0x4C; endrec[46] = 0x4F; endrec[47] = 0x42;
    memcpy(extra, endrec, ENC_ENDREC);
    memcpy(extra + ENC_ENDREC, thash, 16);
    env5[0] = BP_KIND_END; env5[1] = 0; env5[2] = 0; env5[3] = 0;
    bp_write_le32(env5 + 4, w->nl + 16U);
    rc = bp_frame_seal(&w->keys, env5, extra, ENC_ENDREC + 16U, NULL, 0, nonce, NULL, tag);
    if (rc != BP_CRYPTO_OK) return rc == BP_CRYPTO_E_ENTROPY ? BP_ERR_ENTROPY : enc_map_crypto(rc);
    memcpy(end, nonce, w->nl);
    memcpy(end + w->nl, tag, 16);
    memcpy(end + w->nl + 16, thash, 16);
    memcpy(end + w->nl + 32, endrec, ENC_ENDREC);
    rc = enc_io_write(w->io, end, es_size);
    if (rc != BP_OK) return rc;
    w->pos = enc_add32(w->pos, es_size);
    rc = enc_w_volume_end(w, 1);
    if (rc != BP_OK) return rc;
    w->failed = 0;
    w->finalized = 1;
    return BP_OK;
}

int bp_enc_output_size(const bp_enc_writer_t *w, bp_uint64 *size)
{
    if (w == NULL || size == NULL || !w->finalized) return BP_ERR_INVALID_ARG;
    *size = enc_add32(w->pos, ENC_VT);
    return BP_OK;
}

/* ---- append -------------------------------------------------------------------------------- */

/* a one-volume source over a stream the caller keeps */
typedef struct { bp_io_t *io; } enc_single_t;

static bp_io_t *enc_single_open(void *user, bp_uint16 number, int reason)
{
    enc_single_t *s = (enc_single_t *)user;
    if (reason != BP_OK) return NULL;
    if (number != 0 && number != BP_VOLUME_LAST_REQUEST) return NULL;
    return s->io;
}

static void enc_single_close(void *user, bp_io_t *io)
{
    (void)user;
    (void)io;
}

int bp_enc_open_append(bp_enc_writer_t **out, bp_io_t *io, const bp_enc_append_t *p)
{
    encr_t r;
    enc_single_t single;
    bp_enc_params_t par;
    bp_volume_source_t src;
    bp_enc_writer_t *w = NULL;
    bp_uint32 i, lo, hi, rl;
    bp_uint8 *rec;
    int rc;

    if (out == NULL || io == NULL || p == NULL || io->write == NULL || io->read == NULL || io->seek == NULL) return BP_ERR_INVALID_ARG;
    *out = NULL;
    memset(&par, 0, sizeof par);
    par.secret = p->secret;
    par.secret_len = p->secret_len;
    single.io = io;
    memset(&src, 0, sizeof src);
    src.open = enc_single_open;
    src.close = enc_single_close;
    src.user = &single;
    enc_init(&r, &src, &par);
    rc = enc_open_table(&r);
    if (rc == BP_OK && r.count != 1) rc = BP_ERR_VOLUME;
    /* verify every entry before anything is changed (and count their frames for the key-use budget) */
    for (i = 0; rc == BP_OK && i < r.entry_count; i++) {
        bp_entry_t entry;
        enc_entry_t st;
        bp_uint16 ev = 0;
        bp_uint64 eo = BP_UINT64_ZERO;

        memset(&entry, 0, sizeof entry);
        rc = enc_entry_begin(&r, &r.recs[i], &st, &entry);
        if (rc != BP_OK) break;
        rc = enc_entry_data(&r, &r.recs[i], &st, &entry, NULL, NULL, &ev, &eo);
        if (rc == BP_OK) rc = enc_check_follow(&r, i, ev, eo);
        free(entry.name);
    }
    if (rc == BP_OK && r.revision >= BP_MAX_REVISION) rc = BP_ERR_KEY_BUDGET;
    if (rc != BP_OK) { enc_free(&r); return rc; }

    w = (bp_enc_writer_t *)calloc(1, sizeof *w);
    if (w == NULL) { enc_free(&r); return BP_ERR_NOMEM; }
    w->io = io;
    w->keys = r.keys;
    w->kp = r.kp;
    w->aead = r.aead;
    w->nl = r.nl;
    w->set_id = r.set_id;
    memcpy(w->creator, r.creator, 4);
    memcpy(w->keyhdr, r.keyhdr, ENC_KH);
    rc = BP_OK;
    if (bp_frame_body_limits(w->aead, BP_KIND_BLOCK, &lo, &hi) != BP_CRYPTO_OK) rc = BP_ERR_INVALID_ARG;
    w->block_size = p->block_size != 0 ? p->block_size : (hi - 8U < 32768U ? hi - 8U : 32768U);
    if (rc == BP_OK && w->block_size > hi - 8U) rc = BP_ERR_INVALID_ARG;
    if (rc == BP_OK && bp_frame_body_limits(w->aead, BP_KIND_TABLE_CHUNK, &lo, &hi) != BP_CRYPTO_OK) rc = BP_ERR_INVALID_ARG;
    w->chunk_limit = p->chunk_limit != 0 ? p->chunk_limit : hi;
    if (rc == BP_OK && (w->chunk_limit > hi || w->chunk_limit <= ENC_TABLE_HDR)) rc = BP_ERR_INVALID_ARG;
    w->eov_min = 512U;
    w->revision = r.revision + 1U;
    w->present_revision = r.revision;
    w->present_chunks = r.chunks;
    if (r.entry_frames > 0xFFFFFFFFUL - r.chunks - 1U) { enc_free(&r); free(w); return BP_ERR_KEY_BUDGET; }
    w->frames = r.entry_frames + r.chunks + 1U;
    w->bytes = bp_u64_sub(bp_u64_sub(r.size, bp_u64_from_u32(ENC_BODY0)), bp_u64_from_u32(ENC_VT));
    w->entries = r.entry_count;
    w->total_orig = r.total_orig;
    /* the old records, rebuilt from the verified table, and their chunk boundaries */
    w->old_n = r.chunks;
    w->old_counts = (bp_uint32 *)malloc((size_t)(r.chunks != 0 ? r.chunks : 1U) * sizeof(bp_uint32));
    w->lens = (bp_uint32 *)malloc((size_t)(r.entry_count != 0 ? r.entry_count : 1U) * sizeof(bp_uint32));
    w->lens_cap = r.entry_count != 0 ? r.entry_count : 1U;
    if (rc == BP_OK && (w->old_counts == NULL || w->lens == NULL)) rc = BP_ERR_NOMEM;
    if (rc == BP_OK) {
        bp_uint32 total = 0;
        memcpy(w->old_counts, r.chunk_counts, (size_t)r.chunks * sizeof(bp_uint32));
        for (i = 0; i < r.entry_count; i++) {
            rl = 2U + r.recs[i].e.name_len + ENC_REC_TAIL;
            w->lens[i] = rl;
            if (total + rl < total) rc = BP_ERR_OVERFLOW;
            total += rl;
        }
        if (rc == BP_OK) {
            w->rec = (bp_uint8 *)malloc((size_t)(total != 0 ? total : 1U));
            w->rec_cap = total != 0 ? total : 1U;
            if (w->rec == NULL) rc = BP_ERR_NOMEM;
        }
        for (i = 0; rc == BP_OK && i < r.entry_count; i++) {
            const bp_entry_t *e = &r.recs[i].e;
            bp_uint32 k;
            rec = w->rec + w->rec_len;
            bp_write_le16(rec, e->name_len);
            memcpy(rec + 2, e->name, e->name_len);
            k = 2U + e->name_len;
            bp_write_le64(rec + k, e->original_size);
            bp_write_le64(rec + k + 8, e->compressed_size);
            rec[k + 16] = e->entry_type;
            rec[k + 17] = e->platform;
            bp_write_le64(rec + k + 18, e->mtime);
            bp_write_le16(rec + k + 26, e->volume);
            bp_write_le64(rec + k + 28, e->offset);
            rec[k + 36] = e->method;
            bp_write_le32(rec + k + 37, r.recs[i].frame_size);
            bp_write_le32(rec + k + 41, e->checksum);
            bp_write_le16(rec + k + 45, e->flags);
            memcpy(rec + k + 47, r.recs[i].commit, 16);
            w->rec_len += w->lens[i];
            {   /* the names already in the set, so that an added entry cannot repeat one (the table would be corrupt) */
                char *copy = (char *)malloc((size_t)e->name_len + 1U);
                if (copy == NULL) { rc = BP_ERR_NOMEM; break; }
                memcpy(copy, e->name, e->name_len);
                copy[e->name_len] = '\0';
                rc = bp_metadata_group_record(&w->group, &copy, e->entry_type, e->platform, 1);
                free(copy);     /* NULL when the tracker took it */
                if (rc != BP_OK) { if (rc == BP_ERR_CORRUPT) rc = BP_ERR_INVALID_ARG; break; }
            }
        }
    }
    if (rc == BP_OK) {
        /* new frames start where the old table began (the old table and end structure are overwritten) */
        w->vol = 0;
        w->pos = r.table_offset;
        rc = enc_io_seek(io, w->pos);
    }
    enc_free(&r);
    if (rc != BP_OK) {
        bp_enc_close(w);
        return rc;
    }
    *out = w;
    return BP_OK;
}

