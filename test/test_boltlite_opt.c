/*
 * test_boltlite_opt.c -- tests for the BoltLite optimal-parse encoder (level 2).
 *
 *   make boltlite-opt-test
 *
 * Every output is decoded with the production decoder and compared with the
 * input. The same bitstream as the fast encoder is expected, so the decoder is
 * the whole contract. Files named on the command line are also compressed and
 * their sizes reported (the corpus is not part of the repository).
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "boltlite.h"

static int failures = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { failures++; \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static unsigned long rng = 88172645463325252UL;
static unsigned rnd(void)
{
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    return (unsigned)((rng >> 11) & 0x7FFFFFFFUL);
}

static void gen(bp_uint8 *p, unsigned long n, int kind)
{
    unsigned long i;
    static const char words[] = "the quick brown fox jumps over a lazy dog and then the cat sat on the mat\n";
    for (i = 0; i < n; i++) {
        switch (kind) {
        case 0: p[i] = (bp_uint8)rnd(); break;                              /* random */
        case 1: p[i] = (bp_uint8)((i * 7UL + (i >> 5)) & 255); break;       /* pattern */
        case 2: p[i] = (bp_uint8)(i % 300 < 250 ? 0 : rnd()); break;        /* runs */
        case 3: p[i] = (bp_uint8)words[(i + (rnd() % 5 == 0 ? rnd() % 13 : 0)) % (sizeof words - 1)]; break;
        default: p[i] = (bp_uint8)((rnd() % 4 == 0) ? rnd() : (i > 20 ? p[i - 1 - rnd() % 20] : 7)); break;
        }
    }
}

static unsigned long total_opt, total_fast;
static bp_uint8 *fast_work, *opt_work;

static void one(const bp_uint8 *d, unsigned long n, const char *what)
{
    bp_uint8 *enc, *dec;
    bp_uint32 co, cf;
    enc = (bp_uint8 *)malloc(BOLTLITE_COMPRESS_BOUND(n) + 16);
    dec = (bp_uint8 *)malloc(n + 16);
    co = boltlite_compress_opt(d, (bp_uint32)n, enc, opt_work);
    CHECK(co > 0);
    if (co > 0) {
        int rc = boltlite_decompress(enc, co, dec, (bp_uint32)n, NULL);
        CHECK(rc == BP_OK);
        CHECK(memcmp(dec, d, n) == 0);
        if (rc != BP_OK || memcmp(dec, d, n) != 0)
            fprintf(stderr, "  (%s, %lu bytes)\n", what, n);
    }
    cf = boltlite_compress(d, (bp_uint32)n, enc, fast_work);
    total_opt += co; total_fast += cf;
    free(enc); free(dec);
}

int main(int argc, char **argv)
{
    static const unsigned long sizes[] = { 1, 2, 3, 4, 5, 8, 9, 17, 100, 1000, 4095, 4096, 4097, 8191, 8192, 8193,
                                           12000, 16384, 20000, 65536, 100000, 300000 };
    int kind, s, a;

    fast_work = (bp_uint8 *)malloc(BOLTLITE_WORK_SIZE);
    opt_work = (bp_uint8 *)malloc(boltlite_opt_work_size());
    CHECK(boltlite_opt_work_size() > 0);

    /* level dispatch */
    CHECK(boltlite_level_work_size(1) == BOLTLITE_WORK_SIZE);
    CHECK(boltlite_level_work_size(2) == boltlite_opt_work_size());

    for (kind = 0; kind < 5; kind++)
        for (s = 0; s < (int)(sizeof sizes / sizeof sizes[0]); s++) {
            bp_uint8 *d = (bp_uint8 *)malloc(sizes[s] + 8);
            char what[32];
            gen(d, sizes[s], kind);
            sprintf(what, "kind %d", kind);
            one(d, sizes[s], what);
            free(d);
        }
    CHECK(total_opt <= total_fast);
    printf("synthetic data: optimal %lu bytes, fast %lu bytes (%.2f%% smaller)\n", total_opt, total_fast,
           100.0 * (double)(total_fast - total_opt) / (double)total_fast);

    /* level 2 through the dispatcher, and a bad argument */
    {
        bp_uint8 d[100], enc[BOLTLITE_COMPRESS_BOUND(100)], dec[100];
        bp_uint32 c;
        memset(d, 'A', sizeof d);
        c = boltlite_compress_level(d, sizeof d, enc, opt_work, 2);
        CHECK(c > 0 && boltlite_decompress(enc, c, dec, sizeof d, NULL) == BP_OK && memcmp(d, dec, sizeof d) == 0);
        c = boltlite_compress_level(d, sizeof d, enc, fast_work, 1);
        CHECK(c > 0 && boltlite_decompress(enc, c, dec, sizeof d, NULL) == BP_OK && memcmp(d, dec, sizeof d) == 0);
        CHECK(boltlite_compress_opt(NULL, 10, enc, opt_work) == 0);
        CHECK(boltlite_compress_opt(d, 0, enc, opt_work) == 0);
        CHECK(boltlite_compress_opt(d, sizeof d, enc, NULL) == 0);
    }

    /* files given on the command line, in 32 KiB blocks like the archive writer */
    for (a = 1; a < argc; a++) {
        FILE *f = fopen(argv[a], "rb");
        long sz, off;
        bp_uint8 *buf;
        unsigned long to = 0, tf = 0;
        if (!f) continue;
        fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
        buf = (bp_uint8 *)malloc((size_t)sz + 1);
        if (sz > 0 && fread(buf, 1, (size_t)sz, f) == (size_t)sz) {
            for (off = 0; off < sz; off += 32768) {
                unsigned long n = (unsigned long)((sz - off) < 32768 ? (sz - off) : 32768);
                unsigned long b0 = total_opt, b1 = total_fast;
                one(buf + off, n, argv[a]);
                to += total_opt - b0; tf += total_fast - b1;
            }
            printf("%s: %ld bytes, fast %lu, optimal %lu (%.1f%% smaller)\n", argv[a], sz, tf, to,
                   tf ? 100.0 * (double)(tf - to) / (double)tf : 0.0);
        }
        fclose(f); free(buf);
    }
    free(fast_work); free(opt_work);
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
