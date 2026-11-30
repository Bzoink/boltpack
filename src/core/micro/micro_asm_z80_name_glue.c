/*
 * micro_asm_z80_name_glue.c -- C entry point for the Z80 assembly name check (EXPERIMENTAL).
 * Compile micro_crc.c with -DMU_ASM_NAME when linking this file.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include "micro.h"

const mu_u8 *mu_a_name;
unsigned mu_a_namelen;
unsigned char mu_a_ok;

extern void mu_name_core(void);

int mu_name_ok(const mu_u8 *name, unsigned len)
{
    if (name == 0) return 0;
    mu_a_name = name;
    mu_a_namelen = len;
    mu_name_core();
    return mu_a_ok;
}
