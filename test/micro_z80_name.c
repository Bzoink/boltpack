/*
 * micro_z80_name.c -- ucsim_z80 test: the Z80 assembly name check against the C one: every single
 * byte, every pair of bytes, every triple from a UTF-8-sensitive alphabet, random longer names,
 * and the length limits (EXPERIMENTAL; see make micro-z80-test). The counters are left in memory at 0xFF00.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#include <string.h>
#include "micro.h"

int mu_name_ok_c(const mu_u8 *name, unsigned len);

static mu_u8 nm[70];
static mu_u32 bad, tested, accepted;
#ifndef NAME_QUICK
#define KSTEP 2U
#define LSTEP 3U
#define NRAND 6000U
#else
#define KSTEP 4U
#define LSTEP 6U
#define NRAND 1500U
#endif

static void both(unsigned len)
{
    int a = mu_name_ok(nm, len) != 0, c = mu_name_ok_c(nm, len) != 0;
    tested++;
    if (c) accepted++;
    if (a != c) {
        bad++;
    }
}

/* bytes where UTF-8 rules, controls and separators change */
static const mu_u8 alpha[] = { 0x00, 0x1F, 0x20, 0x2E, 0x2F, 0x5C, 0x61, 0x7E, 0x7F, 0x80, 0x8F, 0x90, 0x9F, 0xA0,
                               0xBF, 0xC0, 0xC1, 0xC2, 0xDF, 0xE0, 0xE1, 0xEC, 0xED, 0xEE, 0xEF, 0xF0, 0xF1, 0xF3,
                               0xF4, 0xF5, 0xFF };
#define NA ((unsigned)sizeof alpha)

static mu_u32 seed = 2024UL;
static unsigned rnd(void) { seed = seed * 1103515245UL + 12345UL; return (unsigned)((seed >> 16) & 0x7FFFU); }

int main(void)
{
    unsigned i, j, k, l, n;

    for (i = 0; i < 256U; i++) { nm[0] = (mu_u8)i; both(1U); }
    for (i = 0; i < 256U; i++)
        for (j = 0; j < 256U; j++) { nm[0] = (mu_u8)i; nm[1] = (mu_u8)j; both(2U); }
    for (i = 0; i < NA; i++)
        for (j = 0; j < NA; j++)
            for (k = 0; k < NA; k++) { nm[0] = alpha[i]; nm[1] = alpha[j]; nm[2] = alpha[k]; both(3U); }
    /* four bytes: a leading letter, then three from the alphabet */
    for (i = 0; i < NA; i++)
        for (j = 0; j < NA; j++)
            for (k = 0; k < NA; k += KSTEP)
                for (l = 0; l < NA; l += LSTEP) { nm[0] = alpha[i]; nm[1] = alpha[j]; nm[2] = alpha[k]; nm[3] = alpha[l]; both(4U); }
    for (i = 0; i < NRAND; i++) {
        n = 1U + rnd() % 12U;
        for (j = 0; j < n; j++) nm[j] = (rnd() & 3U) ? alpha[rnd() % NA] : (mu_u8)(0x41U + rnd() % 26U);
        both(n);
    }
    /* length limits and multi-byte sequences at the end */
    for (i = 0; i < 70U; i++) nm[i] = (mu_u8)'x';
    both(0U); both(62U); both(63U); both(64U); both(65U);
    for (i = 0; i < 31U; i++) { nm[2U * i] = 0xC3U; nm[2U * i + 1U] = 0xA9U; }
    nm[62] = (mu_u8)'x';
    both(63U);                                     /* 31 e-acute and a letter: valid */
    both(62U); both(61U);                          /* the last one cuts an e-acute in two */
    nm[0] = (mu_u8)'.'; nm[1] = (mu_u8)'.'; nm[2] = (mu_u8)'.'; both(1U); both(2U); both(3U);
    nm[0] = (mu_u8)'a'; nm[1] = (mu_u8)'.'; both(2U);
    nm[0] = (mu_u8)'.'; nm[1] = (mu_u8)'a'; both(2U);
    *(volatile unsigned *)0xFF00 = (unsigned)(tested & 0xFFFFUL); *(volatile unsigned *)0xFF02 = (unsigned)(tested >> 16);
    *(volatile unsigned *)0xFF04 = (unsigned)(bad & 0xFFFFUL);    *(volatile unsigned *)0xFF06 = (unsigned)(bad >> 16);
    *(volatile unsigned *)0xFF08 = 0xD0E5U;
    return 0;
}
