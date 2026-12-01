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
#if !defined(MU_NO_LITE_ENCODE) && !defined(MU_HOST_IO)
#ifndef MU_HASH
#define MU_HASH 512U            /* entries of the encoder's hash table, power of 2 */
#endif
#ifndef MU_INSERT_SKIPPED
#define MU_INSERT_SKIPPED 1     /* hash every position inside a match (better, slower) */
#endif

#ifdef MU_ASM_LITE_MATCH
extern unsigned __fastcall__ mu_lite_match_6502(const mu_u8 *a, const mu_u8 *b, unsigned limit);
#define MU_MATCH(a, b, n) mu_lite_match_6502((a), (b), (n))
#elif defined(MU_ASM_LITE_MATCH_Z80)
extern unsigned mu_lite_match_z80(const mu_u8 *a, const mu_u8 *b, unsigned limit) __sdcccall(1);
#define MU_MATCH(a, b, n) mu_lite_match_z80((a), (b), (n))
#else
static unsigned mu_lite_match_c(const mu_u8 *a, const mu_u8 *b, unsigned limit)
{
    unsigned k;
    for (k = 0U; k < limit && a[k] == b[k]; k++) { }
    return k;
}
#define MU_MATCH(a, b, n) mu_lite_match_c((a), (b), (n))
#endif

#if MU_HASH == 512U && defined(MU_ASM_LITE_MATCH)
extern unsigned __fastcall__ mu_lite_hash_6502(const mu_u8 *p, unsigned pos, unsigned count);
#define MU_HASH_INSERT(p, pos, count) mu_lite_hash_6502((p), (pos), (count))
#elif MU_HASH == 512U && defined(MU_ASM_LITE_MATCH_Z80)
extern unsigned mu_lite_hash_z80(const mu_u8 *p, unsigned pos, unsigned count) __sdcccall(1);
#define MU_HASH_INSERT(p, pos, count) mu_lite_hash_z80((p), (pos), (count))
#endif

#ifdef MU_HASH_INSERT
unsigned mu_head[MU_HASH];       /* shared with the assembly hash routine */
#else
static unsigned mu_head[MU_HASH];
#define MU_H(p) ((((unsigned)(p)[0]) ^ ((unsigned)(p)[1] << 2) ^ ((unsigned)(p)[2] << 4)) & (MU_HASH - 1U))
#endif

/* Greedy encoder: one candidate per 3-byte hash, plus the repeat distance. It
 * writes the unchanged BoltLite bitstream. Output never exceeds n bytes (it
 * gives up and returns 0 first), so dst needs only n bytes. */
unsigned mu_lite_encode(const mu_u8 *s, unsigned n, mu_u8 *d)
{
    unsigned i = 0U, o = 0U, fo = 0U, nsym = 0U, last = 0U;
    unsigned cand, dd, dist, len, k, lim, cl;
#ifndef MU_HASH_INSERT
    unsigned h;
#endif

    if (s == 0 || d == 0 || n < 8U || n > 8192U) return 0U;
    for (k = 0U; k < MU_HASH; k++) mu_head[k] = 0U;
    while (i < n) {
        if (o + 4U >= n) return 0U;
        if ((nsym & 7U) == 0U) { fo = o++; d[fo] = 0; }
        len = 0U; dist = 0U;
        lim = n - i;
        if (last != 0U && i >= last) {
            cl = lim < 66U ? lim : 66U;
            k = MU_MATCH(s + i, s + i - last, cl);
            if (k >= 3U) { len = k; dist = last; }
        }
        if (i + 2U < n) {
#ifdef MU_HASH_INSERT
            cand = MU_HASH_INSERT(s + i, i + 1U, 1U);
#else
            h = MU_H(s + i);
            cand = mu_head[h];
            mu_head[h] = i + 1U;
#endif
            if (cand != 0U && len < 10U) {
                dd = i - (cand - 1U);
                if (dd <= 4096U && dd != last) {
                    cl = lim < 10U ? lim : 10U;
                    k = MU_MATCH(s + i, s + i - dd, cl);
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
#ifdef MU_HASH_INSERT
        /* A match implies lim >= 3. Stop before the last incomplete triple. */
        k = len < lim - 2U ? len : lim - 2U;
        if (k > 1U) MU_HASH_INSERT(s + i + 1U, i + 2U, k - 1U);
#else
        for (k = 1U; k < len; k++)
            if (i + k + 2U < n) mu_head[MU_H(s + i + k)] = i + k + 1U;
#endif
#endif
        i += len; nsym++;
    }
    return o < n ? o : 0U;
}

#endif /* !MU_NO_LITE_ENCODE && !MU_HOST_IO */

/* ------------------------------------------------------------------ writer */

#ifdef MU_HOST_IO
#define WRITE(buf, n) port->write(port->user, buf, n)
#define READ(buf, n) port->read(port->user, buf, n)
#define COMPRESS(buf, n, out) port->compress(port->user, buf, n, out)
#define BLOCK_CODE port->code
#define WR(buf, n) wr(port, buf, n)
#else
static unsigned mu_wcode;
#define WRITE(buf, n) mu_dst_write(buf, n)
#define READ(buf, n) mu_src_read(buf, n)
#define COMPRESS(buf, n, out) mu_lite_encode(buf, n, out)
#define BLOCK_CODE mu_wcode
#define WR(buf, n) wr(buf, n)
#endif

static int wr(MU_WRITER_PARAM const mu_u8 *buf, unsigned n)
{
    return WRITE(buf, n) == 0 ? 0 : 1;
}

MU_WRITER_API int mu_write_begin(MU_WRITER_PARAM unsigned code)
{
    mu_u8 h[10];
    mu_u16 crc;

    if (code < MU_MIN_CODE || code > MU_MAX_CODE) return MU_ERR_ARG;
    h[0] = 0x42; h[1] = 0x4F; h[2] = 0x4C; h[3] = 0x54;   /* BOLT, as numbers: see micro_crc.c */
    h[4] = (mu_u8)(MU_FORMAT_VERSION & 255U); h[5] = (mu_u8)(MU_FORMAT_VERSION >> 8);
    h[6] = (mu_u8)code; h[7] = 0;
    crc = mu_crc16(0U, h, 8U);
    h[8] = (mu_u8)(crc & 255U); h[9] = (mu_u8)(crc >> 8);
    BLOCK_CODE = code;
    return WR(h, 10U) ? MU_ERR_IO : MU_OK;
}

MU_WRITER_API int mu_write_entry(MU_WRITER_PARAM const mu_u8 *name, unsigned name_len, mu_u32 size, int method,
                   mu_u8 *inbuf, mu_u8 *outbuf)
{
    mu_u8 f[6], t[2];
    unsigned bs, want, cl;
    mu_u32 remaining;
    mu_u16 crc;
    const mu_u8 *data;

    if (BLOCK_CODE < MU_MIN_CODE || inbuf == 0 || outbuf == 0 || !mu_path_ok(name, name_len) ||
#ifdef MU_NO_LITE_ENCODE
        method != MU_METHOD_STORED
#else
        (method != MU_METHOD_STORED && method != MU_METHOD_LITE)
#endif
        ) return MU_ERR_ARG;
    bs = 1U << BLOCK_CODE;
    t[0] = (mu_u8)name_len;
    if (WR(t, 1U) || WR(name, name_len)) return MU_ERR_IO;
    f[0] = (mu_u8)(size & 255UL); f[1] = (mu_u8)((size >> 8) & 255UL);
    f[2] = (mu_u8)((size >> 16) & 255UL); f[3] = (mu_u8)((size >> 24) & 255UL);
    f[4] = (mu_u8)method; f[5] = 0;
    if (WR(f, 6U)) return MU_ERR_IO;
    crc = 0U;
    remaining = size;
    while (remaining != 0UL) {
        want = (remaining < (mu_u32)bs) ? (unsigned)remaining : bs;
        if (READ(inbuf, want) != want) return MU_ERR_IO;
        crc = mu_crc16(crc, inbuf, want);
        data = inbuf;
        cl = want;
#ifndef MU_NO_LITE_ENCODE
        if (method == MU_METHOD_LITE) {
            unsigned c = COMPRESS(inbuf, want, outbuf);
            if (c != 0U && c < want) { data = outbuf; cl = c; }
        }
#endif
        t[0] = (mu_u8)(cl & 255U); t[1] = (mu_u8)(cl >> 8);
        if (WR(t, 2U) || WR(data, cl)) return MU_ERR_IO;
        remaining -= (mu_u32)want;
    }
    if (READ(f, 1U) != 0U) return MU_ERR_IO;     /* source longer than size */
    t[0] = (mu_u8)(crc & 255U); t[1] = (mu_u8)(crc >> 8);
    return WR(t, 2U) ? MU_ERR_IO : MU_OK;
}

MU_WRITER_API int mu_write_dir(MU_WRITER_PARAM const mu_u8 *name, unsigned name_len)
{
    mu_u8 f[6], t[2];
    if (BLOCK_CODE < MU_MIN_CODE || !mu_path_ok(name, name_len)) return MU_ERR_ARG;
    t[0] = (mu_u8)name_len;
    if (WR(t, 1U) || WR(name, name_len)) return MU_ERR_IO;
    f[0] = 0U; f[1] = 0U; f[2] = 0U; f[3] = 0U;
    f[4] = MU_METHOD_STORED; f[5] = 1U;
    t[0] = 0U; t[1] = 0U;
    if (WR(f, 6U) || WR(t, 2U)) return MU_ERR_IO;
    return MU_OK;
}

#ifdef MU_HOST_IO
MU_WRITER_API int mu_write_end(mu_writer_t *port)
#else
MU_WRITER_API int mu_write_end(void)
#endif
{
    mu_u8 z = 0;
    return WR(&z, 1U) ? MU_ERR_IO : MU_OK;
}
