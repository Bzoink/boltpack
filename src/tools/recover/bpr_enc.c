/*
 * bpr_enc.c -- format 8 frame recovery
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#include "bpr.h"

#ifdef BPR_ENCRYPTION
#include "archive_name.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#define FRAME_OVERHEAD 12u
#define ORDINAL_WINDOW 64u
#define SCAN_WINDOW 16384u

typedef struct {
    uint64_t off, pos;
    uint32_t orig, comp, ordinal;
    int vol;
    uint8_t tag[BP_TAG_LEN];
    const char *hole;
} enc_block;

struct bpr_enc_entry {
    enc_block *block;
    size_t n, cap;
    uint8_t id[16];
};

typedef struct {
    uint32_t size, pt;
    unsigned kind, flags;
    uint8_t *nonce, *tag;
} enc_frame;

struct bpr_enc {
    bp_keyparams kp;
    bp_keys keys;
    unsigned nl;
    uint8_t kh[BPR_KEY_HDR];
    int have_key, unlocked, public_end;
    const char *key_status;
    uint64_t frames[5], bytes[5], crc_bad, auth_bad, unattributed, unplaced;
    uint64_t end_off[BPR_MAX_VOLUMES];
};

typedef struct {
    bpr_ctx *c;
    uint8_t *wire, *plain;
    size_t wire_cap, plain_cap;
    int active, gap, last_block;
    uint32_t ordinal;
    uint64_t pos;
    const char *loss;
    bp_hash_ctx hash;
} enc_scan;

static uint64_t native64(bp_uint64 v)
{
    return ((uint64_t)v.hi << 32) | v.lo;
}

static bp_uint64 core64(uint64_t v)
{
    bp_uint64 n;
    n.lo = (bp_uint32)v;
    n.hi = (bp_uint32)(v >> 32);
    return n;
}

static int compatible(const bpr_vol *v)
{
    return !v->conflict && (!v->hdr_ok || v->hdr_version == 8);
}

static int key_header(const bpr_vol *v, uint8_t kh[BPR_KEY_HDR], bp_keyparams *kp)
{
    if (!v->key_ok || !compatible(v) ||
        bpr_file_read(v->f, BPR_VOL_HDR, kh, BPR_KEY_HDR) != 0 ||
        memcmp(kh, "BKEY", 4) != 0 || bpr_crc32(0, kh, 48) != bpr_le32(kh + 48) ||
        kh[4] != 1 || kh[7] != 1) return 0;
    memset(kp, 0, sizeof *kp);
    kp->kdf = kh[5];
    kp->aead = kh[6];
    kp->m_cost_kib = bpr_le32(kh + 8);
    kp->t_cost = bpr_le16(kh + 12);
    kp->lanes = kh[14];
    kp->norm_version = kh[15];
    memcpy(kp->salt, kh + 16, 16);
    return bp_keyparams_check(kp, NULL) == BP_CRYPTO_OK;
}

int bpr_enc_kdf(const bpr_ctx *c)
{
    uint8_t kh[BPR_KEY_HDR];
    bp_keyparams kp;
    for (int v = 0; v <= c->max_number; v++)
        if (c->slot[v] && key_header(c->slot[v], kh, &kp)) return kp.kdf;
    return -1;
}

static int unlock(bpr_ctx *c)
{
    struct bpr_enc *s = c->enc;
    s->key_status = "key-header-unavailable";
    for (int v = 0; v <= c->max_number; v++) {
        if (!c->slot[v] || !key_header(c->slot[v], s->kh, &s->kp)) continue;
        s->have_key = 1;
        s->nl = bp_suite_nonce_len(s->kp.aead);
        if (c->secret.secret == NULL) {
            s->key_status = "key-required";
            return 0;
        }
        int rc = bp_enc_recovery_keys(&s->keys, &s->kp, s->kh, core64(c->set_id), &c->secret);
        if (rc == BP_ERR_NOMEM) return -1;
        s->unlocked = rc == BP_OK;
        s->key_status = s->unlocked ? "secret-verified" : "secret-rejected";
        return 0;
    }
    return 0;
}

/* The ordinary table reader checks the physical wrappers on every volume.
 * Present the expected wrappers in memory so damaged copies do not prevent
 * it from authenticating the end and table. Body bytes always come from disk. */
typedef struct {
    bpr_ctx *c;
    const bpr_vol *v;
    int last;
    uint64_t pos;
    uint8_t hdr[BPR_ENC_BODY], trl[BPR_VOL_TRL];
    bp_io_t io;
} table_source;

static long table_read(void *h, void *buf, bp_uint32 n)
{
    table_source *t = h;
    uint64_t body_end = t->v->size - BPR_VOL_TRL;
    if (n > t->v->size - t->pos) return -1;
    if (t->pos < BPR_ENC_BODY) {
        if (n > BPR_ENC_BODY - t->pos) return -1;
        memcpy(buf, t->hdr + t->pos, n);
    } else if (t->pos >= body_end) {
        memcpy(buf, t->trl + (t->pos - body_end), n);
    } else if (n > body_end - t->pos || bpr_file_read(t->v->f, t->pos, buf, n) != 0) {
        return -1;
    }
    t->pos += n;
    return (long)n;
}

static int table_seek(void *h, bp_off_t off, int whence)
{
    table_source *t = h;
    uint64_t base = whence == 2 ? t->v->size : whence == 1 ? t->pos : 0;
    uint64_t pos = base + (uint64_t)off;
    if (pos > t->v->size || (off < 0 && pos > base) || (off > 0 && pos < base))
        return -1;
    t->pos = pos;
    return 0;
}

static bp_off_t table_tell(void *h)
{
    return (bp_off_t)((table_source *)h)->pos;
}

static bp_io_t *table_open(void *user, bp_uint16 number, int reason)
{
    table_source *t = user;
    int v = number == BP_VOLUME_LAST_REQUEST ? t->last : number;
    const bpr_vol *x = bpr_vol_at(t->c, v);
    uint8_t kh[BPR_KEY_HDR];
    if (reason != BP_OK || x == NULL || !compatible(x) ||
        x->size <= BPR_ENC_BODY + BPR_VOL_TRL || x->size > INT64_MAX) return NULL;
    if (x->key_ok && (bpr_file_read(x->f, BPR_VOL_HDR, kh, sizeof kh) != 0 ||
                      memcmp(kh, t->c->enc->kh, sizeof kh) != 0)) return NULL;
    t->v = x;
    t->pos = 0;
    memset(t->hdr, 0, sizeof t->hdr);
    memcpy(t->hdr, "BOLT", 4);
    bp_write_le16(t->hdr + 4, 8);
    bp_write_le64(t->hdr + 8, core64(t->c->set_id));
    bp_write_le16(t->hdr + 16, (bp_uint16)v);
    bp_write_le32(t->hdr + 28, bpr_crc32(0, t->hdr, 28));
    memcpy(t->hdr + BPR_VOL_HDR, t->c->enc->kh, BPR_KEY_HDR);
    memset(t->trl, 0, sizeof t->trl);
    bp_write_le64(t->trl, core64(t->c->set_id));
    bp_write_le16(t->trl + 8, (bp_uint16)v);
    bp_write_le16(t->trl + 10, (bp_uint16)(v == t->last));
    bp_write_le64(t->trl + 16, core64(x->size));
    bp_write_le32(t->trl + 24, bpr_crc32(0, t->trl, 24));
    memcpy(t->trl + 28, "BVOL", 4);
    return &t->io;
}

typedef struct {
    bpr_ctx *c;
    size_t cap;
} records;

static int table_record(const bp_entry_t *src, bp_uint32 hsize, const bp_uint8 *tag, void *user)
{
    records *r = user;
    bpr_table *t = &r->c->table;
    if (t->nrec == r->cap) {
        size_t cap = r->cap ? r->cap * 2 : 64;
        if (cap < r->cap || cap > SIZE_MAX / sizeof *t->rec) return -1;
        bpr_entry *p = realloc(t->rec, cap * sizeof *p);
        if (p == NULL) return -1;
        t->rec = p;
        r->cap = cap;
    }
    bpr_entry *e = &t->rec[t->nrec++];
    memset(e, 0, sizeof *e);
    e->name = malloc((size_t)src->name_len + 1);
    if (e->name == NULL) return -1;
    memcpy(e->name, src->name, (size_t)src->name_len + 1);
    e->name_len = src->name_len;
    e->vol = src->volume;
    e->off = native64(src->offset);
    e->original_size = native64(src->original_size);
    e->comp_size = native64(src->compressed_size);
    e->entry_type = src->entry_type;
    e->platform = src->platform;
    e->mtime = native64(src->mtime);
    e->method = src->method;
    e->header_size = hsize;
    e->checksum = src->checksum;
    e->flags = src->flags;
    memcpy(e->commit, tag, sizeof e->commit);
    e->status = BPR_ST_TABLE_ONLY;
    e->reason = "encrypted-header-unavailable";
    e->table_index = -1;
    e->inside = -1;
    e->need_volume = -1;
    return 0;
}

static int find_end(bpr_ctx *c)
{
    struct bpr_enc *s = c->enc;
    int last = -1;
    for (int v = 0; v <= c->max_number; v++) {
        const bpr_vol *x = c->slot[v];
        uint8_t rec[BPR_END_REC];
        if (x == NULL || !compatible(x) || (x->trl_ok && !x->trl_last) ||
            x->size < BPR_ENC_BODY + BPR_VOL_TRL + BPR_END_REC + 48u ||
            bpr_file_read(x->f, x->size - BPR_VOL_TRL - BPR_END_REC, rec, sizeof rec) != 0 ||
            bpr_le32(rec + 44) != BPR_MAGIC_END ||
            bpr_crc32(0, rec, 40) != bpr_le32(rec + 40) ||
            bpr_le64(rec) != c->set_id || bpr_le16(rec + 8) != v + 1) continue;
        last = v;
        if (s->have_key)
            s->end_off[v] = x->size - BPR_VOL_TRL - BPR_END_REC - 32u - s->nl;
    }
    return last;
}

static int read_table(bpr_ctx *c, int last)
{
    if (last < 0 || !c->enc->unlocked) return 0;
    table_source t = { .c = c, .last = last };
    t.io.handle = &t;
    t.io.read = table_read;
    t.io.seek = table_seek;
    t.io.tell = table_tell;
    bp_volume_source_t src = { table_open, NULL, &t };
    bp_enc_recovery_end end;
    records r = { c, 0 };
    int rc = bp_enc_recovery_table(&src, &c->secret, table_record, &r, &end);
    if (rc == BP_ERR_NOMEM) return -1;
    if (end.count != 0) {
        c->have_end = c->end_at_expected = 1;
        c->end = (bpr_endrec){ .vol = last, .off = native64(end.offset),
            .set_id = c->set_id, .volume_count = end.count, .table_volume = end.table_volume,
            .table_offset = native64(end.table_offset), .table_size = native64(end.table_size),
            .table_crc = end.table_crc, .entry_count = end.entry_count };
        c->volume_count = end.count;
        c->count_source = "end-record";
        c->last_found = 1;
        c->nmissing = 0;
        for (int v = 0; v < c->volume_count; v++)
            if (c->slot[v] == NULL) c->missing[c->nmissing++] = v;
        c->complete = c->nmissing == 0 && c->max_number == last;
    }
    c->table.status = rc == BP_OK ? BPR_TBL_TRUSTED : BPR_TBL_DAMAGED;
    c->table.why = rc == BP_OK ? NULL : "encrypted-table-or-end-unverified";
    c->table.count = end.entry_count;
    c->table.total_orig = native64(end.total_original);
    return 0;
}

static unsigned frame_size(const uint8_t *h, int suite)
{
    bp_uint32 lo, hi;
    unsigned nl = bp_suite_nonce_len(suite);
    uint32_t len = bpr_le32(h + 4);
    if (h[2] != 0 || h[3] != 0 ||
        (h[0] == BP_KIND_BLOCK ? h[1] > 1 : h[1] != 0) ||
        bp_frame_body_limits(suite, h[0], &lo, &hi) != BP_CRYPTO_OK ||
        h[0] > BP_KIND_TABLE_CHUNK || len < lo + nl + BP_TAG_LEN ||
        len > hi + nl + BP_TAG_LEN ||
        (h[0] == BP_KIND_ENTRY_HEADER && len < 28u + nl + BP_TAG_LEN) ||
        (h[0] == BP_KIND_BLOCK && len < 9u + nl + BP_TAG_LEN)) return 0;
    return FRAME_OVERHEAD + len;
}

static int frame_read(const bpr_vol *v, uint64_t off, unsigned size, uint8_t *buf)
{
    return bpr_file_read(v->f, off, buf, size) == 0 &&
        bpr_crc32(0, buf, size - 4u) == bpr_le32(buf + size - 4u);
}

static enc_frame frame_parts(uint8_t *buf, unsigned size, unsigned nl)
{
    return (enc_frame){ .size = size, .pt = size - FRAME_OVERHEAD - nl - BP_TAG_LEN,
        .kind = buf[0], .flags = buf[1], .nonce = buf + 8, .tag = buf + size - 4 - BP_TAG_LEN };
}

static int open_frame(const struct bpr_enc *s, const enc_frame *f, const uint8_t *extra,
                      unsigned exlen, uint8_t *out)
{
    return bp_frame_open(&s->keys, f->nonce - 8, extra, exlen, f->nonce,
                         f->nonce + s->nl, f->pt, f->tag, out) == BP_CRYPTO_OK;
}

static int table_match(bpr_ctx *c, bpr_entry *e)
{
    size_t lo = 0, hi = c->table.nrec;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const bpr_entry *r = &c->table.rec[mid];
        if (r->vol < e->vol || (r->vol == e->vol && r->off < e->off)) lo = mid + 1;
        else hi = mid;
    }
    e->in_table = 0;
    if (lo < c->table.nrec) {
        bpr_entry *r = &c->table.rec[lo];
        if (r->vol == e->vol && r->off == e->off) {
            e->in_table = 1;
            e->table_index = (int)lo;
            if (r->name_len != e->name_len || memcmp(r->name, e->name, e->name_len) ||
                r->header_size != e->header_size || r->original_size != e->original_size ||
                r->method != e->method || r->entry_type != e->entry_type ||
                r->platform != e->platform || r->mtime != e->mtime || r->flags != e->flags)
                return 0;
            r->status = BPR_ST_DAMAGED; /* matched, so no table-only duplicate */
            return 1;
        }
    }
    return 0;
}

static bpr_entry *active(enc_scan *w)
{
    return w->active < 0 ? NULL : &w->c->ent[w->active];
}

static void note_gap(enc_scan *w, const char *reason)
{
    bpr_entry *e = active(w);
    if (e == NULL) return;
    if (w->loss == NULL || strcmp(reason, "authentication-failed") == 0) w->loss = reason;
    if (e->reason == NULL || strcmp(e->reason, "trailer-missing") == 0) e->reason = reason;
    w->gap = 1;
}

static void finish_entry(enc_scan *w)
{
    bpr_entry *e = active(w);
    if (e != NULL && e->status != BPR_ST_OK && w->pos == e->original_size &&
        (e->original_size == 0 || w->last_block) && e->covered_orig == e->original_size)
        e->reason = "trailer-unverified";
    w->active = -1;
    bp_wipe(&w->hash, sizeof w->hash);
}

static int header(enc_scan *w, int v, uint64_t off, const enc_frame *f)
{
    bpr_ctx *c = w->c;
    finish_entry(w);
    if (!open_frame(c->enc, f, NULL, 0, w->plain)) {
        c->enc->auth_bad++;
        return 0;
    }
    uint16_t len = bpr_le16(w->plain);
    if (len == 0 || len > BPR_MAX_NAME || f->pt != 27u + len) return 0;
    const uint8_t *q = w->plain + 2 + len;
    bpr_entry e = { .vol = v, .off = off, .header_size = f->size, .name_len = len,
        .original_size = bpr_le64(q), .method = q[8], .block_size = bpr_le32(q + 9),
        .entry_type = q[13], .platform = q[14], .mtime = bpr_le64(q + 15),
        .flags = bpr_le16(q + 23), .status = BPR_ST_DAMAGED, .reason = "trailer-missing",
        .confidence = BPR_CONF_ISOLATED, .in_table = -1, .table_index = -1,
        .inside = -1, .need_volume = -1, .end_vol = v, .end_off = off + f->size };
    bp_uint32 lo, hi;
    bp_frame_body_limits(c->enc->kp.aead, BP_KIND_BLOCK, &lo, &hi);
    if (e.entry_type > BP_TYPE_DIR ||
        (e.entry_type == BP_TYPE_DIR && e.original_size != 0) ||
        (!(e.flags & BP_ENTRY_FLAG_MTIME_VALID) && e.mtime != 0) ||
        (e.original_size != 0 && (e.block_size == 0 || e.block_size > hi - 8)) ||
        !bp_archive_name_valid((const char *)w->plain + 2, len) ||
        !bp_archive_name_type_valid((const char *)w->plain + 2, len, e.entry_type))
        return 0;
    if (c->nent == c->capent) {
        size_t cap = c->capent ? c->capent * 2 : 64;
        if (cap < c->capent || cap > INT32_MAX || cap > SIZE_MAX / sizeof e) return -1;
        bpr_entry *p = realloc(c->ent, cap * sizeof *p);
        if (p == NULL) return -1;
        c->ent = p;
        c->capent = cap;
    }
    e.name = malloc((size_t)len + 1);
    e.enc = calloc(1, sizeof *e.enc);
    if (e.name == NULL || e.enc == NULL) {
        free(e.name);
        free(e.enc);
        return -1;
    }
    memcpy(e.name, w->plain + 2, len);
    e.name[len] = 0;
    memcpy(e.enc->id, f->nonce, 16);
    if (c->table.status == BPR_TBL_TRUSTED && !table_match(c, &e)) {
        e.confidence = BPR_CONF_SUSPECT;
        e.suspect_reason = e.in_table ? "authenticated-header-table-mismatch" : "not-in-authenticated-table";
    } else if (e.in_table == 1) {
        e.confidence = BPR_CONF_CHAINED;
    }
    w->active = (int)c->nent;
    c->ent[c->nent++] = e;
    w->ordinal = 0;
    w->pos = 0;
    w->gap = w->last_block = 0;
    w->loss = NULL;
    if (bp_hash_init(&w->hash, c->enc->kp.aead, NULL, NULL, 0, 16) != BP_CRYPTO_OK)
        return -1;
    bp_hash_update(&w->hash, f->tag, 16);
    return 0;
}

static int block(enc_scan *w, int v, uint64_t off, const enc_frame *f)
{
    struct bpr_enc *s = w->c->enc;
    bpr_entry *e = active(w);
    if (e == NULL || w->last_block || w->ordinal == UINT32_MAX) {
        s->unattributed++;
        return 0;
    }
    uint8_t aad[20];
    uint32_t ord = w->ordinal;
    unsigned max = (w->gap ? ORDINAL_WINDOW : 1u);
    memcpy(aad, e->enc->id, 16);
    for (unsigned attempt = 0; ; attempt++, ord++) {
        if (attempt == max || ord == UINT32_MAX) {
            s->auth_bad++;
            note_gap(w, "authentication-failed");
            return 0;
        }
        bp_write_le32(aad + 16, ord);
        if (open_frame(s, f, aad, sizeof aad, w->plain)) break;
    }
    uint32_t orig = bpr_le32(w->plain), comp = bpr_le32(w->plain + 4);
    uint64_t pos = w->pos;
    if (orig == 0 || orig > e->block_size || orig > e->original_size ||
        comp == 0 || comp > orig || comp != f->pt - 8u ||
        (orig < e->block_size && !(f->flags & 1u) && off != BPR_ENC_BODY &&
         off + f->size != bpr_read_limit(w->c->slot[v]) &&
         off + f->size != bpr_stream_limit(w->c->slot[v]))) {
        note_gap(w, "authenticated-block-layout");
        return 0;
    }
    if (pos != UINT64_MAX && ord != w->ordinal) {
        uint64_t skip = (uint64_t)(ord - w->ordinal) * e->block_size;
        /* A missing block surrounded by frames in the same volume cannot be
         * a short first/last block. Across volumes its size is ambiguous. */
        if (v != e->end_vol || skip > e->original_size - pos) pos = UINT64_MAX;
        else pos += skip;
    }
    if (pos != UINT64_MAX && (orig > e->original_size - pos ||
        ((f->flags & 1u) != (orig == e->original_size - pos)))) pos = UINT64_MAX;
    if (e->enc->n == e->enc->cap) {
        size_t cap = e->enc->cap ? e->enc->cap * 2 : 16;
        if (cap < e->enc->cap || cap > SIZE_MAX / sizeof(enc_block)) return -1;
        enc_block *b = realloc(e->enc->block, cap * sizeof *b);
        if (b == NULL) return -1;
        e->enc->block = b;
        e->enc->cap = cap;
    }
    enc_block *b = &e->enc->block[e->enc->n++];
    *b = (enc_block){ .off = off, .pos = pos, .orig = orig, .comp = comp, .ordinal = ord,
                      .vol = v, .hole = w->loss };
    memcpy(b->tag, f->tag, 16);
    w->ordinal = ord + 1;
    w->pos = pos == UINT64_MAX ? pos : pos + orig;
    w->last_block = (f->flags & 1u) != 0;
    w->gap = 0;
    w->loss = NULL;
    e->blocks++;
    e->blocks_comp += f->size;
    if (pos != UINT64_MAX) e->covered_orig += orig;
    else {
        s->unplaced++;
        if (e->reason == NULL || strcmp(e->reason, "trailer-missing") == 0)
            e->reason = "block-offset-unknown";
    }
    e->end_vol = v;
    e->end_off = off + f->size;
    bp_hash_update(&w->hash, f->tag, 16);
    return 0;
}

static void trailer(enc_scan *w, int v, uint64_t off, const enc_frame *f)
{
    bpr_entry *e = active(w);
    if (e == NULL) {
        w->c->enc->unattributed++;
        return;
    }
    uint8_t aad[20], commit[16];
    memcpy(aad, e->enc->id, 16);
    bp_write_le32(aad + 16, w->ordinal);
    if (!open_frame(w->c->enc, f, aad, sizeof aad, w->plain)) {
        if (!w->gap) w->c->enc->auth_bad++;
        else w->c->enc->unattributed++;
        note_gap(w, w->gap ? "trailer-ordinal-unknown" : "authentication-failed");
    } else if (w->pos == e->original_size && e->covered_orig == e->original_size &&
               (e->original_size == 0 || w->last_block)) {
        e->comp_size = bpr_le64(w->plain);
        e->checksum = bpr_le32(w->plain + 12);
        bp_hash_update(&w->hash, f->tag, 16);
        bp_hash_final(&w->hash, commit);
        if (e->table_index >= 0) {
            const bpr_entry *r = &w->c->table.rec[e->table_index];
            if (!bp_ct_equal(commit, r->commit, 16) ||
                r->comp_size != e->comp_size || r->checksum != e->checksum) {
                e->confidence = BPR_CONF_SUSPECT;
                e->suspect_reason = "authenticated-entry-commit-mismatch";
            }
        }
        if (e->comp_size == e->blocks_comp && bpr_le32(w->plain + 8) == e->blocks &&
            w->ordinal == e->blocks) {
            e->status = BPR_ST_OK;
            e->reason = NULL;
            e->end_vol = v;
            e->end_off = off + f->size;
        } else {
            e->confidence = BPR_CONF_SUSPECT;
            e->suspect_reason = "authenticated-trailer-layout";
        }
    }
    finish_entry(w);
}

/* Scan local bytes for a sane envelope, then require its CRC. The probe
 * budget bounds expensive false hits in damaged or deliberately crafted data.
 * The normal frame boundary is always tested, even after that budget is used. */
static int scan_volume(enc_scan *w, int v)
{
    bpr_ctx *c = w->c;
    struct bpr_enc *s = c->enc;
    const bpr_vol *x = c->slot[v];
    uint64_t limit = s->end_off[v] ? s->end_off[v] : bpr_read_limit(x);
    uint64_t off = BPR_ENC_BODY, start = 0, budget = x->size;
    uint8_t buf[SCAN_WINDOW];
    size_t n = 0;
    int synced = 1;
    if (!compatible(x)) {
        note_gap(w, "volume-identity");
        return 0;
    }
    if (x->key_ok) {
        uint8_t kh[BPR_KEY_HDR];
        if (s->have_key && (bpr_file_read(x->f, BPR_VOL_HDR, kh, sizeof kh) != 0 ||
                            memcmp(kh, s->kh, sizeof kh) != 0)) {
            note_gap(w, "key-header-mismatch");
            return 0;
        }
        bpr_ivs_add(&c->iv[v], BPR_VOL_HDR, BPR_ENC_BODY, BPR_K_VOLHDR, -1);
    }
    while (off < limit && limit - off >= 8u) {
        if (off < start || off - start > n || n - (size_t)(off - start) < 8u) {
            uint64_t len = limit - off;
            n = len > sizeof buf ? sizeof buf : (size_t)len;
            start = off;
            if (bpr_file_read(x->f, off, buf, n) != 0) {
                note_gap(w, "read-error");
                return 0;
            }
        }
        const uint8_t *h = buf + (size_t)(off - start);
        unsigned sz = frame_size(h, s->have_key ? s->kp.aead : BP_SUITE_S1);
        if (sz == 0 && !s->have_key) sz = frame_size(h, BP_SUITE_S2);
        if (sz != 0 && sz <= limit - off && (synced || sz <= budget)) {
            if (!synced) budget -= sz;
            if (bpr_grow(&w->wire, &w->wire_cap, sz) != 0) return -1;
            if (frame_read(x, off, sz, w->wire)) {
                unsigned kind = h[0];
                static const int kinds[] = { 0, BPR_K_ENTHDR, BPR_K_BLOCK, BPR_K_ENTTRL, BPR_K_TABLE };
                s->frames[kind]++;
                s->bytes[kind] += sz;
                bpr_ivs_add(&c->iv[v], off, off + sz, kinds[kind], -1);
                if (s->unlocked) {
                    enc_frame f = frame_parts(w->wire, sz, s->nl);
                    if (kind != BP_KIND_TABLE_CHUNK &&
                        bpr_grow(&w->plain, &w->plain_cap, f.pt) != 0) return -1;
                    if (kind == BP_KIND_ENTRY_HEADER) {
                        if (header(w, v, off, &f) != 0) return -1;
                    } else if (kind == BP_KIND_BLOCK) {
                        if (block(w, v, off, &f) != 0) return -1;
                    } else if (kind == BP_KIND_ENTRY_TRAILER) {
                        trailer(w, v, off, &f);
                    } else {
                        finish_entry(w);
                    }
                }
                off += sz;
                synced = 1;
                continue;
            }
            if (synced) {
                s->crc_bad++;
                note_gap(w, "frame-crc");
            }
        }
        if (synced) note_gap(w, "frame-gap");
        synced = 0;
        off++;
    }
    if (off != limit) note_gap(w, "frame-truncated");
    if (s->end_off[v])
        bpr_ivs_add(&c->iv[v], limit, bpr_stream_limit(x), BPR_K_ENDREC, -1);
    return 0;
}

static void scan_free(enc_scan *w)
{
    if (w->plain != NULL) bp_wipe(w->plain, (bp_uint32)w->plain_cap);
    free(w->plain);
    free(w->wire);
    free(w);
}

static int chain_reaches_table(const bpr_ctx *c)
{
    if (!c->have_end || c->table.status != BPR_TBL_TRUSTED || c->nent != c->table.nrec)
        return 0;
    int v = 0;
    uint64_t off = BPR_ENC_BODY;
    for (size_t i = 0; i < c->nent; i++) {
        const bpr_entry *e = &c->ent[i];
        if (e->vol != v || e->off != off || e->status != BPR_ST_OK ||
            e->confidence == BPR_CONF_SUSPECT) return 0;
        v = e->end_vol;
        off = e->end_off;
        if (off == bpr_stream_limit(c->slot[v]) && v < c->end.vol) {
            v++;
            off = BPR_ENC_BODY;
        }
    }
    return v == c->end.table_volume && off == c->end.table_offset;
}

int bpr_enc_analyze(bpr_ctx *c)
{
    c->enc = calloc(1, sizeof *c->enc);
    if (c->enc == NULL || unlock(c) != 0) return -1;
    int last = find_end(c);
    c->enc->public_end = last >= 0;
    if (read_table(c, last) != 0) return -1;
    enc_scan *w = calloc(1, sizeof *w);
    if (w == NULL) return -1;
    w->c = c;
    w->active = -1;
    for (int v = 0; v <= c->max_number; v++) {
        if (c->slot[v] == NULL) {
            note_gap(w, "missing-volume");
            bpr_entry *e = active(w);
            if (e != NULL && e->need_volume < 0) e->need_volume = v;
        } else if (scan_volume(w, v) != 0) {
            scan_free(w);
            return -1;
        }
    }
    finish_entry(w);
    scan_free(w);
    for (size_t i = 0; i < c->nent; i++) {
        bpr_entry *e = &c->ent[i];
        if (e->status != BPR_ST_OK || e->confidence == BPR_CONF_SUSPECT) continue;
        uint32_t crc;
        const char *why = bpr_decode_entry(c, e, NULL, NULL, &crc);
        if (why != NULL && strcmp(why, "no-memory") == 0) return -1;
        if (why != NULL || crc != e->checksum) {
            e->status = BPR_ST_DAMAGED;
            e->reason = why ? why : "payload-crc";
        }
    }
    c->chain_reached_table = chain_reaches_table(c);
    return 0;
}

int bpr_enc_block_pos(const bpr_entry *e, size_t i, uint64_t *pos, uint32_t *orig)
{
    if (e->enc == NULL || i >= e->enc->n) return 0;
    *pos = e->enc->block[i].pos;
    *orig = e->enc->block[i].orig;
    return 1;
}

const char *bpr_enc_hole(const bpr_entry *e, size_t i)
{
    if (i < e->enc->n && e->enc->block[i].hole != NULL) return e->enc->block[i].hole;
    return e->reason ? e->reason : "block-offset-unknown";
}

const char *bpr_enc_block(const bpr_ctx *c, const bpr_entry *e, size_t index,
                          bpr_decoder *d, uint32_t *comp, uint32_t *orig)
{
    const enc_block *b = &e->enc->block[index];
    const bpr_vol *v = c->slot[b->vol];
    const struct bpr_enc *s = c->enc;
    uint8_t aad[20];
    unsigned total = FRAME_OVERHEAD + s->nl + BP_TAG_LEN + 8u + b->comp;
    if (bpr_grow(&d->wire, &d->wire_cap, total) != 0) return "no-memory";
    if (!frame_read(v, b->off, total, d->wire) || d->wire[0] != BP_KIND_BLOCK ||
        frame_size(d->wire, s->kp.aead) != total) return "frame-crc";
    enc_frame f = frame_parts(d->wire, total, s->nl);
    if (!bp_ct_equal(b->tag, f.tag, sizeof b->tag)) return "authentication-failed";
    if (bpr_grow(&d->in, &d->in_cap, f.pt) != 0) return "no-memory";
    memcpy(aad, e->enc->id, 16);
    bp_write_le32(aad + 16, b->ordinal);
    if (!open_frame(s, &f, aad, sizeof aad, d->in)) return "authentication-failed";
    *orig = b->orig;
    *comp = b->comp;
    memmove(d->in, d->in + 8, *comp);
    return NULL;
}

int bpr_enc_unlocked(const bpr_ctx *c)
{
    return c->enc && c->enc->unlocked;
}

int bpr_enc_public_end(const bpr_ctx *c)
{
    return c->enc->public_end;
}

int bpr_enc_public_intact(const bpr_ctx *c)
{
    if (!c->complete || c->volume_count < 1 || c->nspan ||
        c->enc->crc_bad || c->enc->auth_bad || c->enc->unattributed || c->enc->unplaced)
        return 0;
    for (int i = 0; i < c->volume_count; i++)
        if (!c->slot[i]->hdr_ok || !c->slot[i]->size_ok || !c->slot[i]->key_ok ||
            !compatible(c->slot[i])) return 0;
    return c->enc->end_off[c->volume_count - 1] != 0;
}

void bpr_enc_report(const bpr_ctx *c, FILE *o, int json)
{
    const struct bpr_enc *s = c->enc;
    const char *names[] = { "", "entry_header", "block", "entry_trailer", "table_chunk" };
    if (json) {
        fprintf(o, "  \"encryption\": {\"suite\": %u, \"status\": \"%s\", \"frames\": {",
                (unsigned)(s->have_key ? s->kp.aead : 0), s->key_status);
        for (unsigned i = 1; i <= 4; i++)
            fprintf(o, "%s\"%s\": {\"count\": %" PRIu64 ", \"bytes\": %" PRIu64 "}",
                    i == 1 ? "" : ", ", names[i], s->frames[i], s->bytes[i]);
        fprintf(o, "}, \"frame_crc_failures\": %" PRIu64 ", \"authentication_failures\": %" PRIu64
                ", \"unattributed_frames\": %" PRIu64 ", \"unplaced_blocks\": %" PRIu64 "},\n",
                s->crc_bad, s->auth_bad, s->unattributed, s->unplaced);
    } else {
        fprintf(o, "Format 8 encryption: %s", s->key_status);
        if (s->have_key) fprintf(o, " (suite S%u)", (unsigned)s->kp.aead);
        fputc('\n', o);
        for (unsigned i = 1; i <= 4; i++)
            fprintf(o, "  %s: %" PRIu64 " frame(s), %" PRIu64 " bytes\n",
                    names[i], s->frames[i], s->bytes[i]);
        fprintf(o, "  Frame CRC failures: %" PRIu64 ", authentication failures: %" PRIu64
                ", unattributed frames: %" PRIu64 ", unplaced blocks: %" PRIu64 "\n",
                s->crc_bad, s->auth_bad, s->unattributed, s->unplaced);
    }
}

void bpr_enc_create_params(const bpr_ctx *c, bp_enc_create_t *p)
{
    const bp_keyparams *kp = &c->enc->kp;
    memset(p, 0, sizeof *p);
    p->secret = c->secret.secret;
    p->secret_len = c->secret.secret_len;
    p->aead = kp->aead;
    p->kdf = kp->kdf;
    p->norm_version = kp->norm_version;
    p->lanes = kp->lanes;
    p->m_cost_kib = kp->m_cost_kib;
    p->t_cost = kp->t_cost;
}

void bpr_enc_free(bpr_ctx *c)
{
    for (size_t i = 0; i < c->nent; i++) {
        struct bpr_enc_entry *e = c->ent[i].enc;
        if (e != NULL) { free(e->block); free(e); }
    }
    if (c->enc != NULL) {
        bp_wipe(c->enc, sizeof *c->enc);
        free(c->enc);
    }
}
#else
typedef int bpr_enc_disabled;
#endif
