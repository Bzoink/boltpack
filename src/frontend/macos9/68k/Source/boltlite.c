/* Low-memory C89 BoltLite encoder/decoder for BoltPack method 1. */

#ifdef __PLAN9__
#include <u.h>
#include <libc.h>
#endif

#include "boltlite.h"
#include "archiver.h"
#include "mini/stack_probe.h"
#if !defined(__PLAN9__)
#include <string.h>
#endif

#define BOLTLITE_WINDOW_MASK (BOLTLITE_WINDOW_SIZE - 1U)
#define BOLTLITE_NIL  0xFFFFU
#if defined(BP_MINI) && defined(SIZEOF_INT) && (SIZEOF_INT < 4)
/* Mini blocks are capped at 32 KiB, so native 16-bit arithmetic is enough
 * for positions, lengths, and distances on DOS/OS/2 16-bit targets. */
typedef unsigned int boltlite_index;
#else
typedef bp_uint32 boltlite_index;
#endif
#ifndef BOLTLITE_SEARCH_LIMIT
#define BOLTLITE_SEARCH_LIMIT 64U
#endif

#if defined(BOLTLITE_8086_ASM)
#if !defined(__WATCOMC__) || !defined(__I86__) || \
    (!defined(__COMPACT__) && !defined(__LARGE__)) || \
    !defined(BP_MINI) || BOLTLITE_HASH_BUCKETS != 1024U
#error BOLTLITE_8086_ASM requires an Open Watcom 16-bit compact or large mini build
#endif

/* Compute the same hash with 251 = 256 - 5 to avoid 8086 multiplies.
 * The intermediate mask is redundant because the final modulus divides 65536. */
static unsigned int boltlite_hash3_8086(const bp_uint8 *src);
#pragma aux boltlite_hash3_8086 = \
    "xor ax,ax"     "mov al,es:[bx]" \
    "mov ch,al"     "xor cl,cl" \
    "mov dx,ax"     "shl ax,1"       "shl ax,1"  "add ax,dx" \
    "sub cx,ax" \
    "xor ax,ax"     "mov al,es:1[bx]" "add cx,ax" \
    "mov dh,cl"     "xor dl,dl" \
    "mov ax,cx"     "shl cx,1"       "shl cx,1"  "add cx,ax" \
    "sub dx,cx" \
    "xor ax,ax"     "mov al,es:2[bx]" "add ax,dx" "and ax,1023" \
    __parm [__es __bx] __value [__ax] __modify __exact [__ax __cx __dx];

/* Both spans are in the same source buffer and contain at least limit
 * bytes. CMPSB advances past a mismatch, so subtract that last byte. */
static boltlite_index boltlite_match_8086(const bp_uint8 *pos,
                                         boltlite_index distance,
                                         boltlite_index limit);
#pragma aux boltlite_match_8086 = \
    "push ds"       "push es"        "pop ds" \
    "mov si,di"     "sub si,bx"      "mov ax,cx" \
    "cld"           "repe cmpsb"     "je matched" \
    "dec ax"        "matched:"       "sub ax,cx" \
    "pop ds" \
    __parm [__es __di] [__bx] [__cx] __value [__ax] \
    __modify __exact [__ax __cx __si __di];

extern int __cdecl boltlite_decode_8086(const bp_uint8 *src, unsigned int src_len,
                                        bp_uint8 *dst, unsigned int dst_len);
#endif

static unsigned int boltlite_hash3(const bp_uint8 *src, boltlite_index src_len,
                               boltlite_index pos)
{
    unsigned int h;
    unsigned int a;
    unsigned int b;
    unsigned int c;
#if defined(BOLTLITE_8086_ASM)
    if (src_len - pos >= 3U) return boltlite_hash3_8086(src + pos);
#endif
    a = (pos < src_len) ? src[pos] : 0x20U;
    b = (pos + 1U < src_len) ? src[pos + 1U] : 0x20U;
    c = (pos + 2U < src_len) ? src[pos + 2U] : 0x20U;
    h = a;
    h = (h * 251U + b) & (BOLTLITE_HASH_BUCKETS - 1U);
    h = (h * 251U + c) & (BOLTLITE_HASH_BUCKETS - 1U);
    return h;
}

static void boltlite_insert(const bp_uint8 *src, boltlite_index src_len, boltlite_index pos,
                        unsigned int bucket,
                        unsigned short *heads, unsigned short *prev,
                        unsigned short *next)
{
    unsigned int slot;
    unsigned short before;

    slot = (unsigned int)(pos & BOLTLITE_WINDOW_MASK);
    if (pos >= BOLTLITE_WINDOW_SIZE) {
        /* Positions enter in order, so the oldest slot ends its chain.
         * Recover its hash only if it is also the chain's head. */
        before = prev[slot];
        if (before == (unsigned short)BOLTLITE_NIL) {
            unsigned int old_bucket = boltlite_hash3(src, src_len,
                                                    pos - BOLTLITE_WINDOW_SIZE);
            heads[old_bucket] = (unsigned short)BOLTLITE_NIL;
        } else {
            next[before] = (unsigned short)BOLTLITE_NIL;
        }
    }

    before = heads[bucket];
    prev[slot] = (unsigned short)BOLTLITE_NIL;
    next[slot] = before;
    if (before != (unsigned short)BOLTLITE_NIL) prev[before] = (unsigned short)slot;
    heads[bucket] = (unsigned short)slot;
}

static void boltlite_find(const bp_uint8 *src, boltlite_index src_len, boltlite_index pos,
                      unsigned short *heads, unsigned short *next, unsigned int bucket,
                      boltlite_index previous_distance,
                      boltlite_index *best_distance, boltlite_index *best_length)
{
    unsigned int searched;
    unsigned short candidate;
    boltlite_index distance;
    boltlite_index limit;
    boltlite_index length;
#ifdef BP_TEST_STACK_HIGHWATER
    static int stack_probed;
    if (!stack_probed) {
        BP_STACK_PROBE();
        stack_probed = 1;
    }
#endif

    *best_distance = 0;
    *best_length = 0;
    limit = src_len - pos;
    if (limit < BOLTLITE_MIN_MATCH) return;
    if (limit > BOLTLITE_MAX_MATCH) limit = BOLTLITE_MAX_MATCH;

    if (previous_distance != 0) {
#if defined(BOLTLITE_8086_ASM)
        length = boltlite_match_8086(src + pos, previous_distance, limit);
#else
        length = 0;
        while (length < limit &&
               src[pos + length] == src[pos - previous_distance + length])
            length++;
#endif
        if (length >= BOLTLITE_MIN_MATCH) {
            *best_distance = previous_distance;
            *best_length = length;
            if (length == limit) return;
        }
    }

    candidate = heads[bucket];
    searched = 0;
    while (candidate != (unsigned short)BOLTLITE_NIL &&
           searched < BOLTLITE_SEARCH_LIMIT) {
        searched++;
        /* Only earlier positions in the window are linked. A slot equal
         * to the current slot is exactly one window back. */
        distance = (pos - (boltlite_index)candidate) & BOLTLITE_WINDOW_MASK;
        if (distance == 0) distance = BOLTLITE_WINDOW_SIZE;
        if (distance != *best_distance) {
#if defined(BOLTLITE_8086_ASM)
            length = boltlite_match_8086(src + pos, distance, limit);
#else
            length = 0;
            while (length < limit &&
                   src[pos + length] == src[pos - distance + length])
                length++;
#endif
            if (length > *best_length) {
                *best_distance = distance;
                *best_length = length;
                if (length == limit) return;
            }
        }
        candidate = next[candidate];
    }
}

/*
 * Token groups use one flag byte per eight symbols, like the existing codec.
 * Match symbols have three encodings:
 *   00xxxxxx: distance 1..8 and length 3..10, packed into one byte.
 *   01xxxxxx: previous distance and length 3..66, packed into one byte.
 *   1xxxxxxx: followed by a byte (12-bit distance, 3-bit length 3..10).
 */
static bp_uint32 boltlite_compress_capacity(const bp_uint8 *src, boltlite_index src_len,
                             bp_uint8 *dst, bp_uint32 dst_capacity,
                             bp_uint8 *work)
{
    unsigned short *heads;
    unsigned short *prev;
    unsigned short *next;
    bp_uint8 code[17]; /* one flag + 8 worst-case two-byte matches */
    boltlite_index pos;
    boltlite_index out;
    boltlite_index distance;
    boltlite_index length;
    boltlite_index next_distance;
    boltlite_index next_length;
    boltlite_index previous_distance;
    boltlite_index consumed;
    unsigned int bucket;
    unsigned int next_bucket;
    unsigned int code_pos;
    unsigned int mask;
    unsigned int flags;
    unsigned int i;
    unsigned int d;
    unsigned int packed;
    int have_match;

    BP_STACK_PROBE();

    if (src == NULL || dst == NULL || work == NULL || src_len == 0) return 0;
    if (dst_capacity < BOLTLITE_COMPRESS_BOUND(src_len)) return 0;

    heads = (unsigned short *)(void *)work;
    prev = (unsigned short *)(void *)(work + BOLTLITE_HASH_BUCKETS * 2U);
    next = (unsigned short *)(void *)(work + BOLTLITE_HASH_BUCKETS * 2U +
                                      BOLTLITE_WINDOW_SIZE * 2U);
    /* A slot's links are initialized when it enters a chain. */
    memset(heads, 0xFF, BOLTLITE_HASH_BUCKETS * sizeof(*heads));

    pos = 0;
    out = 0;
    previous_distance = 0;
    code[0] = 0;
    code_pos = 1;
    mask = 1;
    flags = 0;
    have_match = 0;
    next_bucket = 0;
    next_distance = 0;
    next_length = 0;

    while (pos < src_len) {
        if (have_match) {
            bucket = next_bucket;
            distance = next_distance;
            length = next_length;
            have_match = 0;
        } else {
            bucket = boltlite_hash3(src, src_len, pos);
            boltlite_find(src, src_len, pos, heads, next, bucket, previous_distance,
                      &distance, &length);
        }

        boltlite_insert(src, src_len, pos, bucket, heads, prev, next);
        if (length >= BOLTLITE_MIN_MATCH) {
            /* Reuse the lookahead hash in the next search or insertion. */
            next_bucket = boltlite_hash3(src, src_len, pos + 1U);
            boltlite_find(src, src_len, pos + 1U, heads, next, next_bucket,
                          previous_distance, &next_distance, &next_length);
            if (next_length > length) {
                have_match = 1;
                length = 0;
            }
        }

        if (length >= BOLTLITE_MIN_MATCH) {
            if (distance != previous_distance && length > 10U)
                length = 10U; /* explicit-distance form carries three length bits */
            if (distance <= 8U && length <= 10U) {
                d = (unsigned int)(distance - 1U);
                code[code_pos++] = (bp_uint8)((d << 3) | (unsigned int)(length - 3U));
            } else if (distance == previous_distance && length <= 66U) {
                code[code_pos++] = (bp_uint8)(0x40U | (unsigned int)(length - 3U));
            } else {
                packed = (unsigned int)(((distance - 1U) << 3) | (length - 3U));
                code[code_pos++] = (bp_uint8)(0x80U | (packed >> 8));
                code[code_pos++] = (bp_uint8)(packed & 0xFFU);
            }
            previous_distance = distance;
            consumed = length;
            boltlite_insert(src, src_len, pos + 1U, next_bucket, heads, prev, next);
            for (i = 2; i < consumed; i++) {
                bucket = boltlite_hash3(src, src_len, pos + i);
                boltlite_insert(src, src_len, pos + i, bucket, heads, prev, next);
            }
            pos += consumed;
        } else {
            flags |= mask;
            code[code_pos++] = src[pos];
            pos++;
        }

        mask <<= 1;
        if (mask == 0x100U) {
            code[0] = (bp_uint8)flags;
            if (out + code_pos > dst_capacity) return 0;
            memcpy(dst + out, code, code_pos);
            out += code_pos;
            code[0] = 0;
            code_pos = 1;
            mask = 1;
            flags = 0;
        }
    }

    if (code_pos > 1U) {
        code[0] = (bp_uint8)flags;
        if (out + code_pos > dst_capacity) return 0;
        memcpy(dst + out, code, code_pos);
        out += code_pos;
    }
    return out;
}

bp_uint32 boltlite_compress(const bp_uint8 *src, bp_uint32 src_len,
                        bp_uint8 *dst, bp_uint8 *work)
{
    bp_uint32 capacity;
#if defined(BP_MINI) && defined(SIZEOF_INT) && (SIZEOF_INT < 4)
    if (src_len > BP_MINI_MAX_BLOCK_SIZE) return 0;
#endif
    capacity = BOLTLITE_COMPRESS_BOUND(src_len);
    return boltlite_compress_capacity(src, (boltlite_index)src_len, dst, capacity, work);
}

#if !defined(BP_MINI)
/*
 * Optimal-parse encoder (level 2). It writes the same bitstream as the
 * encoder above, so every reader decodes it unchanged; only the choice of
 * tokens differs. It is a dynamic program over positions with the previous
 * match distance as state (the repeat token depends on it), run on segments
 * of BOLTLITE_OPT_SEGMENT bytes. Matches may reach back into earlier
 * segments (the 4 KiB window) but not past the end of the segment. Costs are
 * in bits: a literal is 9, a one-byte token 9, an explicit token 17.
 */
#define BLO_SEG   BOLTLITE_OPT_SEGMENT
#define BLO_CAP   24U           /* states kept per position */
#define BLO_THR   30U           /* drop states this many bits worse than the best */
#define BLO_DEPTH 128U          /* hash chain steps per position */
#define BLO_HBITS 13U
#define BLO_HSIZE (1U << BLO_HBITS)
#define BLO_PICK  6U            /* longest candidates tried per position */
#define BLO_NIL   0xFFFFFFFFUL

typedef struct {
    bp_uint32 cost;
    bp_uint16 d;                /* previous match distance, 0 = none */
    bp_uint16 pp;               /* position (in the segment) of the parent state */
    bp_uint8  pi;               /* index of the parent state at that position */
} blo_state;

typedef struct {
    blo_state *st;              /* (BLO_SEG + 1) * BLO_CAP states */
    bp_uint8  *cnt;             /* BLO_SEG + 1 */
    bp_uint32 *heads;           /* BLO_HSIZE */
    bp_uint32 *chain;           /* BLO_SEG + window */
    bp_uint16 *op_len;          /* BLO_SEG */
    bp_uint16 *op_dist;         /* BLO_SEG */
} blo_work;

bp_uint32 boltlite_opt_work_size(void)
{
    return (bp_uint32)((BLO_SEG + 1U) * BLO_CAP * sizeof(blo_state) + (BLO_SEG + 1U) +
                       BLO_HSIZE * 4U + (BLO_SEG + BOLTLITE_WINDOW_SIZE) * 4U +
                       2U * BLO_SEG * 2U + 64U);
}

static void blo_layout(void *mem, blo_work *w)
{
    bp_uint8 *p = (bp_uint8 *)mem;

    w->st = (blo_state *)(void *)p;
    p += (size_t)(BLO_SEG + 1U) * BLO_CAP * sizeof(blo_state);
    w->heads = (bp_uint32 *)(void *)p;
    p += (size_t)BLO_HSIZE * 4U;
    w->chain = (bp_uint32 *)(void *)p;
    p += (size_t)(BLO_SEG + BOLTLITE_WINDOW_SIZE) * 4U;
    w->op_len = (bp_uint16 *)(void *)p;
    p += (size_t)BLO_SEG * 2U;
    w->op_dist = (bp_uint16 *)(void *)p;
    p += (size_t)BLO_SEG * 2U;
    w->cnt = p;
}

#define BLO_S(w, p, i) ((w)->st[(size_t)(p) * BLO_CAP + (i)])

static unsigned int blo_hash(const bp_uint8 *s)
{
    bp_uint32 h;

    h = (bp_uint32)s[0] * 506832829UL ^ (bp_uint32)s[1] * 2654435761UL ^
        (bp_uint32)s[2] * 40503UL;
    return (unsigned int)((h & 0xFFFFFFFFUL) >> (32U - BLO_HBITS));
}

/* Keep the cheapest way to reach position p with previous distance d. */
static void blo_ins(blo_work *w, unsigned int p, unsigned int d, bp_uint32 cost,
                    unsigned int pp, unsigned int pi)
{
    unsigned int i, n = w->cnt[p], worst = 0;
    bp_uint32 wc = 0;
    blo_state *s;

    for (i = 0; i < n; i++) {
        if (BLO_S(w, p, i).d == d) {
            if (cost < BLO_S(w, p, i).cost) { s = &BLO_S(w, p, i); goto set; }
            return;
        }
    }
    if (n < BLO_CAP) {
        s = &BLO_S(w, p, n);
        w->cnt[p] = (bp_uint8)(n + 1U);
        goto set;
    }
    for (i = 0; i < n; i++)
        if (BLO_S(w, p, i).cost >= wc) { wc = BLO_S(w, p, i).cost; worst = i; }
    if (cost >= wc) return;
    s = &BLO_S(w, p, worst);
set:
    s->cost = cost;
    s->d = (bp_uint16)d;
    s->pp = (bp_uint16)pp;
    s->pi = (bp_uint8)pi;
}

/* Length of the common run at position a and a - d, at most maxl and not
 * past end. */
static unsigned int blo_run(const bp_uint8 *src, bp_uint32 a, unsigned int d,
                            bp_uint32 end, unsigned int maxl)
{
    unsigned int l = 0;

    while (l < maxl && a + l < end && src[a + l] == src[a + l - d]) l++;
    return l;
}

bp_uint32 boltlite_compress_opt(const bp_uint8 *src, bp_uint32 src_len,
                                bp_uint8 *dst, void *work_mem)
{
    blo_work w;
    bp_uint32 seg, seg_end, ws, a, q, out, capacity;
    bp_uint8 code[17];
    unsigned int code_pos, mask, flags, prev_dist, m, p, i, j, k, l, nops, o;

    if (src == NULL || dst == NULL || work_mem == NULL || src_len == 0) return 0;
    capacity = BOLTLITE_COMPRESS_BOUND(src_len);
    blo_layout(work_mem, &w);

    out = 0;
    code[0] = 0;
    code_pos = 1;
    mask = 1;
    flags = 0;
    prev_dist = 0;

    for (seg = 0; seg < src_len; seg = seg_end) {
        seg_end = (src_len - seg > BLO_SEG) ? seg + BLO_SEG : src_len;
        m = (unsigned int)(seg_end - seg);
        ws = (seg > BOLTLITE_WINDOW_SIZE) ? seg - BOLTLITE_WINDOW_SIZE : 0;

        for (p = 0; p <= m; p++) w.cnt[p] = 0;
        for (i = 0; i < BLO_HSIZE; i++) w.heads[i] = BLO_NIL;
        for (q = ws; q < seg; q++)                     /* the window before the segment */
            if (q + 2U < src_len) {
                i = blo_hash(src + q);
                w.chain[q - ws] = w.heads[i];
                w.heads[i] = q - ws;
            }

        blo_ins(&w, 0, prev_dist, 0, 0, 0);
        for (p = 0; p <= m; p++) {
            bp_uint32 best;
            unsigned int bi, kept, cd[BLO_PICK + 1U], cl[BLO_PICK + 1U], nc;
            unsigned int sd, sl;                       /* best distance <= 8 */

            a = seg + p;
            best = 0xFFFFFFFFUL;
            bi = 0;
            for (i = 0; i < w.cnt[p]; i++)
                if (BLO_S(&w, p, i).cost < best) { best = BLO_S(&w, p, i).cost; bi = i; }
            if (p == m) break;
            kept = 0;                                  /* prune and compact */
            for (i = 0; i < w.cnt[p]; i++) {
                if (BLO_S(&w, p, i).cost <= best + BLO_THR) {
                    if (i != kept) BLO_S(&w, p, kept) = BLO_S(&w, p, i);
                    if (i == bi) bi = kept;
                    kept++;
                }
            }
            w.cnt[p] = (bp_uint8)kept;

            for (i = 0; i < kept; i++) {               /* literal and repeat moves */
                blo_state *s = &BLO_S(&w, p, i);
                unsigned int L;

                blo_ins(&w, p + 1U, s->d, s->cost + 9U, p, i);
                if (s->d != 0U && a >= s->d) {
                    L = blo_run(src, a, s->d, seg_end, BOLTLITE_MAX_MATCH);
                    for (l = 3; l <= L; l++)
                        blo_ins(&w, p + l, s->d, s->cost + 9U, p, i);
                }
            }

            /* new distances, from the cheapest state */
            nc = 0;
            sd = 0;
            sl = 0;
            if (p + 3U <= m && a + 2U < src_len) {
                bp_uint32 cand = w.heads[blo_hash(src + a)];
                unsigned int depth = 0;

                while (cand != BLO_NIL && depth < BLO_DEPTH) {
                    unsigned int d = (unsigned int)(a - (ws + cand)), L;

                    if (d > BOLTLITE_WINDOW_SIZE) break;
                    L = blo_run(src, a, d, seg_end, 10U);
                    if (L >= 3U) {
                        if (d <= 8U && L > sl) { sl = L; sd = d; }
                        if (nc < BLO_PICK) {
                            cd[nc] = d; cl[nc] = L; nc++;
                        } else {
                            unsigned int sm = 0;
                            for (j = 1; j < nc; j++) if (cl[j] < cl[sm]) sm = j;
                            if (L > cl[sm]) { cd[sm] = d; cl[sm] = L; }
                        }
                    }
                    cand = w.chain[cand];
                    depth++;
                }
                if (sd != 0U) {                        /* always try the best short one */
                    int have = 0;
                    for (j = 0; j < nc; j++) if (cd[j] == sd) have = 1;
                    if (!have) {
                        if (nc < BLO_PICK + 1U) { cd[nc] = sd; cl[nc] = sl; nc++; }
                        else { cd[0] = sd; cl[0] = sl; }
                    }
                }
                for (j = 0; j < nc; j++) {
                    for (l = 3; l <= cl[j]; l++)
                        blo_ins(&w, p + l, cd[j], best + ((cd[j] <= 8U) ? 9U : 17U), p, bi);
                }
            }

            if (a + 2U < src_len) {                    /* this position joins the chains */
                k = blo_hash(src + a);
                w.chain[a - ws] = w.heads[k];
                w.heads[k] = (bp_uint32)(a - ws);
            }
        }

        /* backtrack from the cheapest state at the end of the segment */
        {
            bp_uint32 best = 0xFFFFFFFFUL;
            unsigned int bi = 0, cp = m, ci;

            for (i = 0; i < w.cnt[m]; i++)
                if (BLO_S(&w, m, i).cost < best) { best = BLO_S(&w, m, i).cost; bi = i; }
            ci = bi;
            nops = 0;
            while (cp > 0U) {
                blo_state *s = &BLO_S(&w, cp, ci);
                w.op_len[nops] = (bp_uint16)(cp - s->pp);
                w.op_dist[nops] = (bp_uint16)((cp - s->pp == 1U) ? 0U : s->d);
                nops++;
                { unsigned int ppp = s->pp, pii = s->pi; cp = ppp; ci = pii; }
            }
        }

        /* write the tokens of this segment in order */
        a = seg;
        for (o = nops; o > 0U; o--) {
            unsigned int len = w.op_len[o - 1U], dist = w.op_dist[o - 1U];

            if (dist == 0U) {                          /* literal */
                flags |= mask;
                code[code_pos++] = src[a];
            } else if (dist <= 8U && len <= 10U) {
                code[code_pos++] = (bp_uint8)(((dist - 1U) << 3) | (len - 3U));
                prev_dist = dist;
            } else if (dist == prev_dist && len <= 66U) {
                code[code_pos++] = (bp_uint8)(0x40U | (len - 3U));
            } else {
                unsigned int packed = ((dist - 1U) << 3) | (len - 3U);
                code[code_pos++] = (bp_uint8)(0x80U | (packed >> 8));
                code[code_pos++] = (bp_uint8)(packed & 0xFFU);
                prev_dist = dist;
            }
            a += len;
            mask <<= 1;
            if (mask == 0x100U) {
                code[0] = (bp_uint8)flags;
                if (out + code_pos > capacity) return 0;
                memcpy(dst + out, code, code_pos);
                out += code_pos;
                code[0] = 0;
                code_pos = 1;
                mask = 1;
                flags = 0;
            }
        }
    }

    if (code_pos > 1U) {
        code[0] = (bp_uint8)flags;
        if (out + code_pos > capacity) return 0;
        memcpy(dst + out, code, code_pos);
        out += code_pos;
    }
    return out;
}
#endif /* !BP_MINI */

/* Level 1 (and anything below 2) is the fast encoder; level 2 is the optimal
 * parse where it is built (not in the mini builds). Same bitstream either way. */
bp_uint32 boltlite_level_work_size(unsigned int level)
{
#if !defined(BP_MINI)
    if (level >= 2U) return boltlite_opt_work_size();
#else
    (void)level;
#endif
    return BOLTLITE_WORK_SIZE;
}

bp_uint32 boltlite_compress_level(const bp_uint8 *src, bp_uint32 src_len,
                                  bp_uint8 *dst, void *work, unsigned int level)
{
#if !defined(BP_MINI)
    if (level >= 2U) return boltlite_compress_opt(src, src_len, dst, work);
#else
    (void)level;
#endif
    return boltlite_compress(src, src_len, dst, (bp_uint8 *)work);
}

#if !defined(BOLTLITE_8086_ASM)
static int boltlite_decompress_capacity(const bp_uint8 *src, boltlite_index src_len,
                         bp_uint8 *dst, boltlite_index dst_capacity)
{
    boltlite_index in;
    boltlite_index out;
    boltlite_index distance;
    boltlite_index length;
    unsigned int packed;
    unsigned int flags;
    unsigned int count;
    unsigned int token;
    unsigned int b0;
    unsigned int b1;
    unsigned int mask;

    BP_STACK_PROBE();

    if (src == NULL || dst == NULL || src_len == 0 || dst_capacity == 0) return 0;
    in = 0;
    out = 0;
    distance = 0;
    flags = 0;
    count = 0;
    while (out < dst_capacity) {
        if (count == 0) {
            if (in >= src_len) return 0;
            flags = src[in++];
            count = 8;
        }
        mask = flags & 1U;
        flags >>= 1;
        count--;
        if (mask != 0) {
            if (in >= src_len) return 0;
            dst[out++] = src[in++];
            continue;
        }
        if (in >= src_len) return 0;
        token = src[in++];
        if ((token & 0xC0U) == 0) {
            distance = ((token >> 3) & 7U) + 1U;
            length = (token & 7U) + 3U;
        } else if ((token & 0xC0U) == 0x40U) {
            if (distance == 0) return 0;
            length = (token & 0x3FU) + 3U;
        } else {
            if (in >= src_len) return 0;
            b0 = token & 0x7FU;
            b1 = src[in++];
            packed = (b0 << 8) | b1;
            distance = ((packed >> 3) & 0x0FFFU) + 1U;
            length = (packed & 7U) + 3U;
        }
        if (distance == 0 || distance > out || length > dst_capacity - out) return 0;
        if (distance == 1U) {
            memset(dst + out, dst[out - 1U], (size_t)length);
        } else if (distance >= length) {
            memcpy(dst + out, dst + out - distance, (size_t)length);
        } else {
            const bp_uint8 *ref = dst + out - distance;
            bp_uint8 *target = dst + out;
            const bp_uint8 *end = target + length;

            /* Overlapping matches can read bytes written by this copy. */
            do {
                *target++ = *ref++;
            } while (target != end);
        }
        out += length;
    }
    return in == src_len;
}
#endif

int boltlite_decompress(const bp_uint8 *src, bp_uint32 src_len,
                    bp_uint8 *dst, bp_uint32 dst_len, bp_uint8 *work)
{
    int ok;
    (void)work;
#if defined(BP_MINI) && defined(SIZEOF_INT) && (SIZEOF_INT < 4)
    if (src_len > BOLTLITE_COMPRESS_BOUND(BP_MINI_MAX_BLOCK_SIZE) ||
        dst_len > BP_MINI_MAX_BLOCK_SIZE)
        return BP_ERR_CORRUPT;
#endif
#if defined(BOLTLITE_8086_ASM)
    BP_STACK_PROBE();
    if (src == NULL || dst == NULL || src_len == 0 || dst_len == 0)
        return BP_ERR_CORRUPT;
    ok = boltlite_decode_8086(src, (boltlite_index)src_len, dst, (boltlite_index)dst_len);
#else
    ok = boltlite_decompress_capacity(src, (boltlite_index)src_len, dst,
                                      (boltlite_index)dst_len);
#endif
    return ok ? BP_OK : BP_ERR_CORRUPT;
}
