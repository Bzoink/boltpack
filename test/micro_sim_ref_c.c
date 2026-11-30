/*
 * micro_sim_ref_c.c -- the pure C decoder under other names, so micro_sim_diff.c
 * can compare it with the assembly one (EXPERIMENTAL).
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#define mu_lite_decode mu_lite_decode_c
#define mu_extract mu_extract_c
#undef MU_ASM_LITE_DECODE
#include "micro_dec.c"
