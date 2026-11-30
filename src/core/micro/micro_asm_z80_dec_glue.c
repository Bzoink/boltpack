/*
 * micro_asm_z80_dec_glue.c -- C entry point for the Z80 assembly decoder (EXPERIMENTAL).
 * Compile the matching C file with -DMU_ASM_LITE_DECODE for micro_dec.c.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include "micro.h"

const mu_u8 *mu_a_src;
mu_u8 *mu_a_dst;
unsigned mu_a_srclen, mu_a_dstlen;
unsigned char mu_a_rc;

extern void mu_lite_decode_core(void);

int mu_lite_decode(const mu_u8 *src, unsigned src_len, mu_u8 *dst, unsigned dst_len)
{
    if (src == 0 || dst == 0 || src_len == 0U || dst_len == 0U ||
        src_len > 8192U || dst_len > 8192U) return MU_ERR_CORRUPT;
    mu_a_src = src; mu_a_srclen = src_len;
    mu_a_dst = dst; mu_a_dstlen = dst_len;
    mu_lite_decode_core();
    return mu_a_rc == 0 ? MU_OK : MU_ERR_CORRUPT;
}
