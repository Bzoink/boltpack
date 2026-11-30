/*
 * micro_asm_6502_crc_glue.c -- C entry point for the 6502 assembly CRC (EXPERIMENTAL).
 * Compile the matching C file with -DMU_ASM_CRC16 for micro_crc.c.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include "micro.h"

mu_u16 mu_a_crc;
const mu_u8 *mu_a_buf;
unsigned mu_a_n;

extern void mu_crc16_core(void);

mu_u16 mu_crc16(mu_u16 crc, const mu_u8 *buf, unsigned n)
{
    mu_a_crc = crc; mu_a_buf = buf; mu_a_n = n;
    mu_crc16_core();
    return mu_a_crc;
}
