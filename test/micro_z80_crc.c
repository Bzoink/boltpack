/*
 * micro_z80_crc.c -- ucsim_z80 test: the Z80 assembly CRC-16/XMODEM against a bitwise C
 * reference, over many lengths and alignments (EXPERIMENTAL; see make micro-z80-test).
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#include "micro.h"
/* the port the linked reader and writer expect; this test never calls them */
unsigned mu_in_read(mu_u8 *b, unsigned n) { (void)b; (void)n; return 0; }
int mu_out_begin(const mu_u8 *a, unsigned l, mu_u32 s, int m, int t) { (void)a; (void)l; (void)s; (void)m; (void)t; return 1; }
int mu_out_write(const mu_u8 *b, unsigned n) { (void)b; (void)n; return 1; }
void mu_out_end(int s) { (void)s; }
int mu_dst_write(const mu_u8 *b, unsigned n) { (void)b; (void)n; return 1; }
unsigned mu_src_read(mu_u8 *b, unsigned n) { (void)b; (void)n; return 0; }
static unsigned char buf[2400];
static unsigned long seed = 99UL;
static unsigned rnd(void) { seed = seed * 1103515245UL + 12345UL; return (unsigned)((seed >> 16) & 0x7FFFU); }
static mu_u16 ref(mu_u16 c, const unsigned char *b, unsigned n)
{
    unsigned i, k, x = c;
    for (i = 0; i < n; i++) { x ^= (unsigned)b[i] << 8; for (k = 0; k < 8; k++) x = (x & 0x8000U) ? ((x << 1) ^ 0x1021U) : (x << 1); x &= 0xFFFFU; }
    return (mu_u16)x;
}
int main(void)
{
    static const unsigned lens[] = { 0, 1, 2, 3, 7, 8, 15, 16, 17, 100, 254, 255, 256, 257, 258, 300, 511, 512, 513, 767, 768, 769, 1000, 1024, 1025, 1100, 1500, 2048, 2049, 2300 };
    unsigned i, j, bad = 0, off, done = 0;
    mu_u16 a, r;
    for (i = 0; i < 2400U; i++) buf[i] = (unsigned char)rnd();
    a = mu_crc16(0, (const mu_u8 *)"123456789", 9);
    if (a != 0x31C3U) bad++;
    for (j = 0; j < sizeof lens / sizeof lens[0]; j++)
        for (off = 0; off < 9; off++) {
            unsigned n = lens[j]; mu_u16 init = (mu_u16)(off * 0x1357U);
            if (off + n > 2400U) continue;
            a = mu_crc16(init, buf + off, n); r = ref(init, buf + off, n);
            if (a != r) bad++;
            /* in two parts */
            if (n > 2U) { mu_u16 p = mu_crc16(init, buf + off, n / 3U); p = mu_crc16(p, buf + off + n / 3U, n - n / 3U); if (p != r) bad++; }
            done++;
        }
    *(volatile unsigned *)0xFF00 = done; *(volatile unsigned *)0xFF02 = bad; *(volatile unsigned *)0xFF04 = 0xD0E5U;
    return 0;
}
