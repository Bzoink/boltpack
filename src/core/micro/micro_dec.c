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
MU_READER_API int mu_lite_decode(const mu_u8 *src, unsigned src_len, mu_u8 *dst, unsigned dst_len)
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

#ifdef MU_HOST_IO
#define READ(buf, n) port->read(port->user, buf, n)
#define BEGIN(name, len, size, method, type) port->begin(port->user, name, len, size, method, type)
#define WRITE(buf, n) port->write(port->user, buf, n)
#define END(status) port->end(port->user, status, compressed)
#else
#define READ(buf, n) mu_in_read(buf, n)
#define BEGIN(name, len, size, method, type) mu_out_begin(name, len, size, method, type)
#define WRITE(buf, n) mu_out_write(buf, n)
#define END(status) mu_out_end(status)
#endif

static int mu_rd(MU_READER_PARAM mu_u8 *buf, unsigned n)
{
    return READ(buf, n) == n ? 0 : 1;
}

#ifdef MU_HOST_IO
#define RD(buf, n) mu_rd(port, buf, n)
#else
#define RD(buf, n) mu_rd(buf, n)
#endif

MU_READER_API int mu_extract(MU_READER_PARAM mu_u8 *inb, mu_u8 *outb)
{
    mu_u8 h[10], name[MU_NAME_MAX], f[6], t[2];
    unsigned code, bs, nl, ol, cl, got;
    mu_u32 size, remaining;
#ifdef MU_HOST_IO
    mu_u32 compressed = 0UL;
#endif
    mu_u16 crc;
    int first = MU_OK, act, extract, ok, st, method, type;
    unsigned version;

    if (inb == 0 || outb == 0) return MU_ERR_ARG;
    got = READ(h, 10U);
    if (got >= 4U && (h[0] != 0x42U || h[1] != 0x4FU ||
                      h[2] != 0x4CU || h[3] != 0x54U))   /* BOLT */
        return MU_ERR_NOT_ARCHIVE;
    if (got < 4U) return MU_ERR_NOT_ARCHIVE;
    if (got < 6U) return MU_ERR_TRUNCATED;
    version = le16(h + 4);
    if (version != MU_FORMAT_VERSION_1 && version != MU_FORMAT_VERSION) return MU_ERR_VERSION;
    if (got < 10U) return MU_ERR_TRUNCATED;
    if (mu_crc16(0U, h, 8U) != le16(h + 8)) return MU_ERR_CORRUPT;
    if (h[7] != 0U) return MU_ERR_UNSUPPORTED;
    code = h[6];
    if (code < MU_MIN_CODE || code > MU_MAX_CODE) return MU_ERR_CORRUPT;
    if (code > MU_BUF_CODE) return MU_ERR_BLOCK_SIZE;
#ifdef MU_HOST_IO
    port->code = code;
    port->version = version;
#endif
    bs = 1U << code;

    for (;;) {
        if (RD(t, 1U)) return MU_ERR_TRUNCATED;
        nl = t[0];
        if (nl == 0U) return first;                 /* end marker */
        if (nl > MU_NAME_MAX) return MU_ERR_UNSUPPORTED;
        if (RD(name, nl)) return MU_ERR_TRUNCATED;
        if (!(version == MU_FORMAT_VERSION_1 ? mu_name_ok(name, nl) : mu_path_ok(name, nl)))
            return MU_ERR_CORRUPT;
        if (RD(f, 6U)) return MU_ERR_TRUNCATED;
        size = le32(f);
        method = f[4];
        type = MU_ENTRY_FILE;
        if (version == MU_FORMAT_VERSION_1) {
            if (f[5] != 0U) return MU_ERR_UNSUPPORTED;
        } else {
            if (f[5] & 0xFEU) return MU_ERR_UNSUPPORTED;
            if (f[5] & 1U) {
                type = MU_ENTRY_DIR;
                if (size != 0UL || method != MU_METHOD_STORED) return MU_ERR_CORRUPT;
            }
        }

#ifdef MU_HOST_IO
        compressed = 0UL;
#endif
        act = BEGIN(name, nl, size, method, type);
        if (act == MU_OUT_ABORT) return MU_ERR_ABORTED;
        extract = (act == MU_OUT_EXTRACT);
        st = MU_OK;
        if (extract && method != MU_METHOD_STORED && method != MU_METHOD_LITE) {
            extract = 0;
#ifdef MU_HOST_IO
            st = MU_ERR_METHOD;
#else
            st = MU_ERR_UNSUPPORTED;
#endif
            END(st);
            if (first == MU_OK) first = st;
        }
        ok = 1;                                     /* still decoding this entry */
        crc = 0U;
        remaining = size;
        while (remaining != 0UL) {
            ol = (remaining < (mu_u32)bs) ? (unsigned)remaining : bs;
            if (RD(t, 2U)) { if (extract) END(MU_ERR_TRUNCATED); return MU_ERR_TRUNCATED; }
            cl = le16(t);
            if (cl < 1U || cl > ol || (method == MU_METHOD_STORED && cl != ol)) {
                if (extract) END(MU_ERR_CORRUPT);
                return MU_ERR_CORRUPT;
            }
            if (RD(inb, cl)) { if (extract) END(MU_ERR_TRUNCATED); return MU_ERR_TRUNCATED; }
#ifdef MU_HOST_IO
            compressed += cl;
#endif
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
                    if (WRITE(piece, ol) != 0) {
                        END(MU_ERR_IO);
                        return MU_ERR_IO;
                    }
                }
            }
            remaining -= (mu_u32)ol;
        }
        if (RD(t, 2U)) { if (extract) END(MU_ERR_TRUNCATED); return MU_ERR_TRUNCATED; }
        if (type == MU_ENTRY_DIR && le16(t) != 0U) {
            if (extract) END(MU_ERR_CORRUPT);
            return MU_ERR_CORRUPT;
        }
        if (extract) {
            if (ok && crc != le16(t)) { ok = 0; st = MU_ERR_CHECKSUM; }
            END(st);
            if (st != MU_OK && first == MU_OK) first = st;
        }
#ifdef MU_HOST_IO
        else if (act == MU_OUT_SKIP) END(MU_OK);
#endif
    }
}

#undef READ
#undef BEGIN
#undef WRITE
#undef END
#undef RD
