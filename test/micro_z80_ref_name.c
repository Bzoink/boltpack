/*
 * micro_z80_ref_name.c -- the pure C name check under another name, so micro_z80_name.c can
 * compare it with the assembly one (EXPERIMENTAL). Compile with -DMU_ASM_CRC16.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#define mu_name_ok mu_name_ok_c
#define mu_path_ok mu_path_ok_c
#undef MU_ASM_NAME
#include "micro_crc.c"
