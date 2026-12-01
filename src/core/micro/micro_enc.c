/*
 * micro_enc.c -- BoltPack Micro reference code, encoder and writer (create-only programs) (EXPERIMENTAL).
 * See micro.h and work/micro-format-spec.md.
 *
 * Strict C89. No malloc, no function pointers. Arithmetic is written for
 * 16-bit int: wider types are used only through mu_u32, and shifts of byte
 * values are cast first.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include "micro.h"

/* Define MU_NO_LITE_ENCODE to leave the BoltLite encoder out: a stored-only writer. */
#ifndef MU_NO_LITE_ENCODE
#ifndef MU_HASH
#define MU_HASH 512U            /* entries of the encoder's hash table, power of 2 */
#endif
#ifndef MU_INSERT_SKIPPED
#define MU_INSERT_SKIPPED 1     /* hash every position inside a match (better, slower) */
#endif

static unsigned mu_head[MU_HASH];

#define MU_H(p) ((((unsigned)(p)[0]) ^ ((unsigned)(p)[1] << 2) ^ ((unsigned)(p)[2] << 4)) & (MU_HASH - 1U))

/* Greedy encoder: one candidate per 3-byte hash, plus the repeat distance. It
 * writes the unchanged BoltLite bitstream. Output never exceeds n bytes (it
 * gives up and returns 0 first), so dst needs only n bytes. */
unsigned mu_lite_encode(const mu_u8 *s, unsigned n, mu_u8 *d)
{
    unsigned i = 0U, o = 0U, fo = 0U, nsym = 0U, last = 0U;
    unsigned h, cand, dd, dist, len, k, lim, cl;

    if (s == 0 || d == 0 || n < 8U || n > 8192U) return 0U;
    for (k = 0U; k < MU_HASH; k++) mu_head[k] = 0U;
    while (i < n) {
        if (o + 4U >= n) return 0U;
        if ((nsym & 7U) == 0U) { fo = o++; d[fo] = 0; }
        len = 0U; dist = 0U;
        lim = n - i;
        if (last != 0U && i >= last) {
            cl = lim < 66U ? lim : 66U;
            for (k = 0U; k < cl && s[i + k] == s[i + k - last]; k++) { }
            if (k >= 3U) { len = k; dist = last; }
        }
        if (i + 2U < n) {
            h = MU_H(s + i);
            cand = mu_head[h];
            mu_head[h] = i + 1U;
            if (cand != 0U && len < 10U) {
                dd = i - (cand - 1U);
                if (dd <= 4096U && dd != last) {
                    cl = lim < 10U ? lim : 10U;
                    for (k = 0U; k < cl && s[i + k] == s[i + k - dd]; k++) { }
                    if (k >= 3U && k > len) { len = k; dist = dd; }
                }
            }
        }
        if (len == 0U) {
            d[fo] = (mu_u8)(d[fo] | (1U << (nsym & 7U)));
            d[o++] = s[i];
            i++; nsym++;
            continue;
        }
        if (dist == last) {
            d[o++] = (mu_u8)(0x40U | (len - 3U));
        } else {
            if (len > 10U) len = 10U;
            if (dist <= 8U) {
                d[o++] = (mu_u8)(((dist - 1U) << 3) | (len - 3U));
            } else {
                k = ((dist - 1U) << 3) | (len - 3U);
                d[o++] = (mu_u8)(0x80U | (k >> 8));
                d[o++] = (mu_u8)(k & 255U);
            }
            last = dist;
        }
#if MU_INSERT_SKIPPED
        for (k = 1U; k < len; k++)
            if (i + k + 2U < n) mu_head[MU_H(s + i + k)] = i + k + 1U;
#endif
        i += len; nsym++;
    }
    return o < n ? o : 0U;
}

#endif /* MU_NO_LITE_ENCODE */

/* ------------------------------------------------------------------ writer */

static unsigned mu_wcode;

static int wr(const mu_u8 *buf, unsigned n)
{
    return mu_dst_write(buf, n) == 0 ? 0 : 1;
}

int mu_write_begin(unsigned code)
{
    mu_u8 h[10];
    mu_u16 crc;

    if (code < MU_MIN_CODE || code > MU_MAX_CODE) return MU_ERR_ARG;
    h[0] = 0x42; h[1] = 0x4F; h[2] = 0x4C; h[3] = 0x54;   /* BOLT, as numbers: see micro_crc.c */
    h[4] = (mu_u8)(MU_FORMAT_VERSION & 255U); h[5] = (mu_u8)(MU_FORMAT_VERSION >> 8);
    h[6] = (mu_u8)code; h[7] = 0;
    crc = mu_crc16(0U, h, 8U);
    h[8] = (mu_u8)(crc & 255U); h[9] = (mu_u8)(crc >> 8);
    mu_wcode = code;
    return wr(h, 10U) ? MU_ERR_IO : MU_OK;
}

int mu_write_entry(const mu_u8 *name, unsigned name_len, mu_u32 size, int method,
                   mu_u8 *inbuf, mu_u8 *outbuf)
{
    mu_u8 f[6], t[2];
    unsigned bs, want, cl;
    mu_u32 remaining;
    mu_u16 crc;
    const mu_u8 *data;

    if (mu_wcode < MU_MIN_CODE || inbuf == 0 || outbuf == 0 || !mu_name_ok(name, name_len) ||
#ifdef MU_NO_LITE_ENCODE
        method != MU_METHOD_STORED
#else
        (method != MU_METHOD_STORED && method != MU_METHOD_LITE)
#endif
        ) return MU_ERR_ARG;
    bs = 1U << mu_wcode;
    t[0] = (mu_u8)name_len;
    if (wr(t, 1U) || wr(name, name_len)) return MU_ERR_IO;
    f[0] = (mu_u8)(size & 255UL); f[1] = (mu_u8)((size >> 8) & 255UL);
    f[2] = (mu_u8)((size >> 16) & 255UL); f[3] = (mu_u8)((size >> 24) & 255UL);
    f[4] = (mu_u8)method; f[5] = 0;
    if (wr(f, 6U)) return MU_ERR_IO;
    crc = 0U;
    remaining = size;
    while (remaining != 0UL) {
        want = (remaining < (mu_u32)bs) ? (unsigned)remaining : bs;
        if (mu_src_read(inbuf, want) != want) return MU_ERR_IO;
        crc = mu_crc16(crc, inbuf, want);
        data = inbuf;
        cl = want;
#ifndef MU_NO_LITE_ENCODE
        if (method == MU_METHOD_LITE) {
            unsigned c = mu_lite_encode(inbuf, want, outbuf);
            if (c != 0U && c < want) { data = outbuf; cl = c; }
        }
#endif
        t[0] = (mu_u8)(cl & 255U); t[1] = (mu_u8)(cl >> 8);
        if (wr(t, 2U) || wr(data, cl)) return MU_ERR_IO;
        remaining -= (mu_u32)want;
    }
    if (mu_src_read(f, 1U) != 0U) return MU_ERR_IO;     /* source longer than size */
    t[0] = (mu_u8)(crc & 255U); t[1] = (mu_u8)(crc >> 8);
    return wr(t, 2U) ? MU_ERR_IO : MU_OK;
}

int mu_write_end(void)
{
    mu_u8 z = 0;
    return wr(&z, 1U) ? MU_ERR_IO : MU_OK;
}
