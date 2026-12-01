/*
 * micro_sim_diff.c -- sim65 test: the 6502 assembly BoltLite decoder against
 * the pure C decoder (EXPERIMENTAL; see make micro-6502-test).
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#include <stdio.h>
#include <string.h>
#include "micro.h"
int mu_lite_decode_c(const mu_u8 *src, unsigned src_len, mu_u8 *dst, unsigned dst_len);
unsigned mu_in_read(mu_u8 *b, unsigned n) { (void)b; (void)n; return 0; }
int mu_out_begin(const mu_u8 *a, unsigned l, mu_u32 s, int m, int t) { (void)a; (void)l; (void)s; (void)m; (void)t; return 1; }
int mu_out_write(const mu_u8 *b, unsigned n) { (void)b; (void)n; return 1; }
void mu_out_end(int s) { (void)s; }
int mu_dst_write(const mu_u8 *b, unsigned n) { (void)b; (void)n; return 1; }
unsigned mu_src_read(mu_u8 *b, unsigned n) { (void)b; (void)n; return 0; }
static mu_u32 seed = 12345UL;
static unsigned rnd(void) { seed = seed * 1103515245UL + 12345UL; return (unsigned)((seed >> 16) & 0x7FFFU); }
static mu_u8 a[64], o1[260], o2[260];
static mu_u8 d[2048], c[2048], r1[2048], r2[2048];

/* builds a valid BoltLite stream symbol by symbol; returns its length, *outlen = decoded length */
static unsigned gen_valid(mu_u8 *st, unsigned *outlen, unsigned maxout, unsigned maxsym)
{
    unsigned o = 0, out = 0, fo = 0, nsym = 0, last = 0, sym, k, dist, len, t;
    sym = 4U + rnd() % maxsym;
    for (t = 0; t < sym && out < maxout - 70U; t++) {
        if ((nsym & 7U) == 0U) { fo = o++; st[fo] = 0; }
        k = rnd() % 10U;
        if (k < 4U || out == 0U) { st[fo] |= (mu_u8)(1U << (nsym & 7U)); st[o++] = (mu_u8)rnd(); out++; }
        else if (k < 6U) {                                   /* short: distance 1..8 */
            dist = 1U + rnd() % 8U; if (dist > out) dist = out;
            len = 3U + rnd() % 8U; st[o++] = (mu_u8)(((dist - 1U) << 3) | (len - 3U)); last = dist; out += len;
        } else if (k < 8U && last != 0U && last <= out) {    /* repeat */
            len = 3U + rnd() % 64U; st[o++] = (mu_u8)(0x40U | (len - 3U)); out += len;
        } else {                                             /* explicit */
            dist = 1U + rnd() % 4096U; if (dist > out) dist = 1U + rnd() % out;
            len = 3U + rnd() % 8U; k = ((dist - 1U) << 3) | (len - 3U);
            st[o++] = (mu_u8)(0x80U | (k >> 8)); st[o++] = (mu_u8)(k & 255U); last = dist; out += len;
        }
        nsym++;
    }
    *outlen = out;
    return o;
}
static mu_u8 gs[6000], g1[9000], g2[9000];
int main(void)
{
    unsigned it, n, dl, i, bad = 0, okc = 0;
    int e1, e2;
    for (it = 0; it < 4000U; it++) {
        n = 1U + rnd() % 40U; dl = 1U + rnd() % 200U;
        for (i = 0; i < n; i++) { unsigned v = rnd(); a[i] = (mu_u8)((v & 3U) == 0U ? 0xFFU : (v & 3U) == 1U ? 0x00U : (v >> 4)); }
        memset(o1, 0xAA, sizeof o1); memset(o2, 0xAA, sizeof o2);
        e1 = mu_lite_decode(a, n, o1, dl);
        e2 = mu_lite_decode_c(a, n, o2, dl);
        if ((e1 == 0) != (e2 == 0)) bad++;
        else if (e1 == 0) { okc++; if (memcmp(o1, o2, dl) != 0) bad++; }
        /* nothing outside the output may change */
        if (o1[dl] != 0xAA) bad++;
    }
    printf("random streams: %u accepted, %u mismatches\n", okc, bad);
    for (it = 0; it < 40U; it++) {
        unsigned cl;
        n = 8U + rnd() % 2000U;
        for (i = 0; i < n; i++) d[i] = (mu_u8)((it & 1U) ? ("abcabcabd the cat"[(i + (rnd() % 7U == 0U ? rnd() % 5U : 0U)) % 17U]) : (mu_u8)(rnd() % 5U ? 0 : rnd()));
        cl = mu_lite_encode(d, n, c);
        if (cl == 0U) continue;
        memset(r1, 0, n); memset(r2, 0, n);
        e1 = mu_lite_decode(c, cl, r1, n); e2 = mu_lite_decode_c(c, cl, r2, n);
        if (e1 != 0 || e2 != 0 || memcmp(r1, d, n) != 0 || memcmp(r2, d, n) != 0) bad++;
        /* one corrupted byte: both must agree */
        c[rnd() % cl] ^= (mu_u8)(1U << (rnd() % 8U));
        e1 = mu_lite_decode(c, cl, r1, n); e2 = mu_lite_decode_c(c, cl, r2, n);
        if ((e1 == 0) != (e2 == 0)) bad++;
        else if (e1 == 0 && memcmp(r1, r2, n) != 0) bad++;
    }
    okc = 0;
    for (it = 0; it < 400U; it++) {
        unsigned ol, sl = gen_valid(gs, &ol, 8000U, (it & 1U) ? 120U : 2500U);
        if (ol == 0U || ol > 8192U) continue;
        memset(g1, 0, ol + 4U); memset(g2, 0, ol + 4U);
        e1 = mu_lite_decode(gs, sl, g1, ol); e2 = mu_lite_decode_c(gs, sl, g2, ol);
        if (e1 != 0 || e2 != 0 || memcmp(g1, g2, ol) != 0) bad++; else okc++;
        /* too short, too long, one byte short of input, one extra input byte: both agree */
        e1 = mu_lite_decode(gs, sl, g1, ol - 1U); e2 = mu_lite_decode_c(gs, sl, g2, ol - 1U);
        if ((e1 == 0) != (e2 == 0)) bad++;
        e1 = mu_lite_decode(gs, sl, g1, ol + 1U); e2 = mu_lite_decode_c(gs, sl, g2, ol + 1U);
        if ((e1 == 0) != (e2 == 0)) bad++;
        if (sl > 1U) { e1 = mu_lite_decode(gs, sl - 1U, g1, ol); e2 = mu_lite_decode_c(gs, sl - 1U, g2, ol); if ((e1 == 0) != (e2 == 0)) bad++; }
        gs[sl] = 0; e1 = mu_lite_decode(gs, sl + 1U, g1, ol); e2 = mu_lite_decode_c(gs, sl + 1U, g2, ol);
        if ((e1 == 0) != (e2 == 0)) bad++;
        if (it & 1U) {
            /* move the output length and input length across the fast/slow thresholds (528 out, 17 in) */
            int dd;
            for (dd = -4; dd <= 4; dd++) {
                if ((int)ol + dd < 1) continue;
                memset(g1, 0, ol + 8U); memset(g2, 0, ol + 8U);
                e1 = mu_lite_decode(gs, sl, g1, (unsigned)((int)ol + dd)); e2 = mu_lite_decode_c(gs, sl, g2, (unsigned)((int)ol + dd));
                if ((e1 == 0) != (e2 == 0)) bad++;
                else if (e1 == 0 && memcmp(g1, g2, ol + dd) != 0) bad++;
                if ((int)sl + dd >= 1) {
                    e1 = mu_lite_decode(gs, (unsigned)((int)sl + dd), g1, ol); e2 = mu_lite_decode_c(gs, (unsigned)((int)sl + dd), g2, ol);
                    if ((e1 == 0) != (e2 == 0)) bad++;
                }
            }
        }
    }
    printf("constructed valid streams: %u decoded identically\n", okc);
    printf("encoder blocks done, total mismatches: %u\n", bad);
    return bad != 0U;
}
