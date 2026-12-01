/*
 * micro_asm_6502_match_glue.c -- C bridge for the 6502 BoltLite match loop.
 * Compile micro_enc.c with -DMU_ASM_LITE_MATCH and link the matching assembly.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include "micro.h"

const mu_u8 *mu_a_match_a, *mu_a_match_b;
unsigned mu_a_match_n, mu_a_match_result;

extern void mu_lite_match_core(void);

unsigned mu_lite_match_6502(const mu_u8 *a, const mu_u8 *b, unsigned limit)
{
    mu_a_match_a = a;
    mu_a_match_b = b;
    mu_a_match_n = limit;
    mu_lite_match_core();
    return mu_a_match_result;
}
