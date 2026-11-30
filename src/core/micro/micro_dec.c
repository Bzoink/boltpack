/*
 * micro_dec.c -- BoltPack Micro reference code, decoder and reader (extract-only programs) (EXPERIMENTAL).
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

/* --------------------------------------------------------------- BoltLite */

#ifndef MU_ASM_LITE_DECODE
int mu_lite_decode(const mu_u8 *src, unsigned src_len, mu_u8 *dst, unsigned dst_len)
{
    unsigned in = 0U, out = 0U, flags = 0U, count = 0U;
    unsigned distance = 0U, length, token, packed, k;

    if (src == 0 || dst == 0 || src_len == 0U || dst_len == 0U ||
        src_len > 8192U || dst_len > 8192U) return MU_ERR_CORRUPT;
    while (out < dst_len) {
        if (count == 0U) {
            if (in >= src_len) return MU_ERR_CORRUPT;
            flags = src[in++];
            count = 8U;
        }
        k = flags & 1U;
        flags >>= 1;
        count--;
        if (in >= src_len) return MU_ERR_CORRUPT;
        if (k != 0U) {
            dst[out++] = src[in++];
            continue;
        }
        token = src[in++];
        if ((token & 0xC0U) == 0U) {
            distance = ((token >> 3) & 7U) + 1U;
            length = (token & 7U) + 3U;
        } else if ((token & 0xC0U) == 0x40U) {
            if (distance == 0U) return MU_ERR_CORRUPT;
            length = (token & 0x3FU) + 3U;
        } else {
            if (in >= src_len) return MU_ERR_CORRUPT;
            packed = ((token & 0x7FU) << 8) | (unsigned)src[in++];
            distance = ((packed >> 3) & 0x0FFFU) + 1U;
            length = (packed & 7U) + 3U;
        }
        if (distance > out || length > dst_len - out) return MU_ERR_CORRUPT;
        for (k = 0U; k < length; k++) {
            dst[out] = dst[out - distance];
            out++;
        }
    }
    return in == src_len ? MU_OK : MU_ERR_CORRUPT;
}
#endif /* MU_ASM_LITE_DECODE */

/* ------------------------------------------------------------------ reader */

static mu_u16 le16(const mu_u8 *p)
{
    return (mu_u16)((unsigned)p[0] | ((unsigned)p[1] << 8));
}

static mu_u32 le32(const mu_u8 *p)
{
    return (mu_u32)p[0] | ((mu_u32)p[1] << 8) | ((mu_u32)p[2] << 16) | ((mu_u32)p[3] << 24);
}

static int rd(mu_u8 *buf, unsigned n)
{
    return mu_in_read(buf, n) == n ? 0 : 1;
}

int mu_extract(mu_u8 *inb, mu_u8 *outb)
{
    mu_u8 h[10], name[MU_NAME_MAX], f[6], t[2];
    unsigned code, bs, nl, ol, cl, got;
    mu_u32 size, remaining;
    mu_u16 crc;
    int first = MU_OK, act, extract, ok, st, method;

    if (inb == 0 || outb == 0) return MU_ERR_ARG;
    got = mu_in_read(h, 10U);
    if (got >= 4U && (h[0] != (mu_u8)'B' || h[1] != (mu_u8)'O' ||
                      h[2] != (mu_u8)'L' || h[3] != (mu_u8)'T'))
        return MU_ERR_NOT_ARCHIVE;
    if (got < 4U) return MU_ERR_NOT_ARCHIVE;
    if (got < 6U) return MU_ERR_TRUNCATED;
    if (le16(h + 4) != MU_FORMAT_VERSION) return MU_ERR_VERSION;
    if (got < 10U) return MU_ERR_TRUNCATED;
    if (mu_crc16(0U, h, 8U) != le16(h + 8)) return MU_ERR_CORRUPT;
    if (h[7] != 0U) return MU_ERR_UNSUPPORTED;
    code = h[6];
    if (code < MU_MIN_CODE || code > MU_MAX_CODE) return MU_ERR_CORRUPT;
    if (code > MU_BUF_CODE) return MU_ERR_BLOCK_SIZE;
    bs = 1U << code;

    for (;;) {
        if (rd(t, 1U)) return MU_ERR_TRUNCATED;
        nl = t[0];
        if (nl == 0U) return first;                 /* end marker */
        if (nl > MU_NAME_MAX) return MU_ERR_UNSUPPORTED;
        if (rd(name, nl)) return MU_ERR_TRUNCATED;
        if (!mu_name_ok(name, nl)) return MU_ERR_CORRUPT;
        if (rd(f, 6U)) return MU_ERR_TRUNCATED;
        size = le32(f);
        method = f[4];
        if (f[5] != 0U) return MU_ERR_UNSUPPORTED;

        act = mu_out_begin(name, nl, size, method);
        if (act == MU_OUT_ABORT) return MU_ERR_ABORTED;
        extract = (act == MU_OUT_EXTRACT);
        st = MU_OK;
        if (extract && method != MU_METHOD_STORED && method != MU_METHOD_LITE) {
            extract = 0;
            st = MU_ERR_UNSUPPORTED;
            mu_out_end(st);
            if (first == MU_OK) first = st;
        }
        ok = 1;                                     /* still decoding this entry */
        crc = 0U;
        remaining = size;
        while (remaining != 0UL) {
            ol = (remaining < (mu_u32)bs) ? (unsigned)remaining : bs;
            if (rd(t, 2U)) { if (extract) mu_out_end(MU_ERR_TRUNCATED); return MU_ERR_TRUNCATED; }
            cl = le16(t);
            if (cl < 1U || cl > ol || (method == MU_METHOD_STORED && cl != ol)) {
                if (extract) mu_out_end(MU_ERR_CORRUPT);
                return MU_ERR_CORRUPT;
            }
            if (rd(inb, cl)) { if (extract) mu_out_end(MU_ERR_TRUNCATED); return MU_ERR_TRUNCATED; }
            if (extract && ok) {
                const mu_u8 *piece = inb;
                if (cl < ol) {
                    if (mu_lite_decode(inb, cl, outb, ol) != MU_OK) {
                        ok = 0; st = MU_ERR_CORRUPT;
                    } else {
                        piece = outb;
                    }
                }
                if (ok) {
                    crc = mu_crc16(crc, piece, ol);
                    if (mu_out_write(piece, ol) != 0) {
                        mu_out_end(MU_ERR_IO);
                        return MU_ERR_IO;
                    }
                }
            }
            remaining -= (mu_u32)ol;
        }
        if (rd(t, 2U)) { if (extract) mu_out_end(MU_ERR_TRUNCATED); return MU_ERR_TRUNCATED; }
        if (extract) {
            if (ok && crc != le16(t)) { ok = 0; st = MU_ERR_CHECKSUM; }
            mu_out_end(st);
            if (st != MU_OK && first == MU_OK) first = st;
        }
    }
}
