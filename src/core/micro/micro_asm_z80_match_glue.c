/*
 * micro_asm_z80_match_glue.c -- C bridge for the Z80 BoltLite match loop.
 * Compile micro_enc.c with -DMU_ASM_LITE_MATCH_Z80 and link the matching assembly.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include "micro.h"

const mu_u8 *mu_z_match_a, *mu_z_match_b;
unsigned mu_z_match_n, mu_z_match_result;

extern void mu_lite_match_z80_core(void);

unsigned mu_lite_match_z80(const mu_u8 *a, const mu_u8 *b, unsigned limit)
{
    mu_z_match_a = a;
    mu_z_match_b = b;
    mu_z_match_n = limit;
    mu_lite_match_z80_core();
    return mu_z_match_result;
}
