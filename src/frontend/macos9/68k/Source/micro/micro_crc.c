/*
 * micro_crc.c -- BoltPack Micro reference code, CRC-16 and names (needed by both directions) (EXPERIMENTAL).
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

/* ------------------------------------------------------------------ CRC-16 */

#ifndef MU_ASM_CRC16
static const mu_u16 mu_crc_tab[16] = {
    0x0000U, 0x1021U, 0x2042U, 0x3063U, 0x4084U, 0x50A5U, 0x60C6U, 0x70E7U,
    0x8108U, 0x9129U, 0xA14AU, 0xB16BU, 0xC18CU, 0xD1ADU, 0xE1CEU, 0xF1EFU
};

MU_READER_API mu_u16 mu_crc16(mu_u16 crc, const mu_u8 *buf, unsigned n)
{
    unsigned c = (unsigned)crc;
    unsigned v;

    while (n != 0U) {
        v = *buf++;
        c = ((c << 4) ^ mu_crc_tab[((c >> 12) ^ (v >> 4)) & 15U]) & 0xFFFFU;
        c = ((c << 4) ^ mu_crc_tab[((c >> 12) ^ v) & 15U]) & 0xFFFFU;
        n--;
    }
    return (mu_u16)c;
}
#endif /* MU_ASM_CRC16 */

/* ------------------------------------------------------------------- names */

#ifndef MU_ASM_NAME
MU_READER_API int mu_name_ok(const mu_u8 *p, unsigned len)
{
    unsigned i = 0U, c, n, k;
    mu_u32 cp;

    if (p == 0 || len < 1U || len > MU_NAME_MAX) return 0;
    if (len == 1U && p[0] == 0x2EU) return 0;      /* '.', written as a number: cc65 turns a character
                                              literal into PETSCII on Commodore targets */
    if (len == 2U && p[0] == 0x2EU && p[1] == 0x2EU) return 0;
    while (i < len) {
        c = p[i++];
        if (c < 0x80U) {
            if (c < 0x20U || c == 0x7FU || c == 0x2FU || c == 0x5CU) return 0;   /* / and \ */
            continue;
        }
        if (c >= 0xC2U && c <= 0xDFU) { n = 1U; cp = (mu_u32)(c & 0x1FU); }
        else if (c >= 0xE0U && c <= 0xEFU) { n = 2U; cp = (mu_u32)(c & 0x0FU); }
        else if (c >= 0xF0U && c <= 0xF4U) { n = 3U; cp = (mu_u32)(c & 0x07U); }
        else return 0;
        if (i + n > len) return 0;
        for (k = 0U; k < n; k++) {
            c = p[i++];
            if ((c & 0xC0U) != 0x80U) return 0;
            cp = (cp << 6) | (mu_u32)(c & 0x3FU);
        }
        if ((n == 2U && cp < 0x800UL) || (n == 3U && cp < 0x10000UL) ||
            (cp >= 0xD800UL && cp <= 0xDFFFUL) || cp > 0x10FFFFUL) return 0;
    }
    return 1;
}
#endif /* MU_ASM_NAME */

/* Micro 1.2 paths use forward slashes and are relative. Validate each
 * component with the 1.1 filename validator so UTF-8 rules stay identical. */
MU_READER_API int mu_path_ok(const mu_u8 *p, unsigned len)
{
    unsigned start = 0U, i;
    if (p == 0 || len < 1U || len > MU_NAME_MAX) return 0;
    for (i = 0U; i <= len; i++) {
        if (i == len || p[i] == 0x2FU) {
            unsigned part = i - start;
            unsigned j;
            if (part == 0U || !mu_name_ok(p + start, part)) return 0;
            for (j = start; j < i; j++) if (p[j] == 0x3AU) return 0;
            start = i + 1U;
        }
    }
    return 1;
}
