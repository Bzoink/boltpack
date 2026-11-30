/*
 * micro_asm_z80_glue.c -- C entry points for the Z80 assembly routines in
 * micro_asm_z80.s (EXPERIMENTAL). Compile micro_dec.c and micro_crc.c with
 * -DMU_ASM_LITE_DECODE -DMU_ASM_CRC16 when linking this file.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include "micro.h"

const mu_u8 *mu_a_src;
mu_u8 *mu_a_dst;
unsigned mu_a_srclen, mu_a_dstlen;
mu_u16 mu_a_crc;
const mu_u8 *mu_a_buf;
unsigned mu_a_n;
unsigned char mu_a_rc;

extern void mu_lite_decode_core(void);
extern void mu_crc16_core(void);

#ifdef MU_ASM_LITE_DECODE
int mu_lite_decode(const mu_u8 *src, unsigned src_len, mu_u8 *dst, unsigned dst_len)
{
    if (src == 0 || dst == 0 || src_len == 0U || dst_len == 0U ||
        src_len > 8192U || dst_len > 8192U) return MU_ERR_CORRUPT;
    mu_a_src = src; mu_a_srclen = src_len;
    mu_a_dst = dst; mu_a_dstlen = dst_len;
    mu_lite_decode_core();
    return mu_a_rc == 0 ? MU_OK : MU_ERR_CORRUPT;
}
#endif

#ifdef MU_ASM_CRC16
mu_u16 mu_crc16(mu_u16 crc, const mu_u8 *buf, unsigned n)
{
    mu_a_crc = crc; mu_a_buf = buf; mu_a_n = n;
    mu_crc16_core();
    return mu_a_crc;
}
#endif
