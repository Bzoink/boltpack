/*
 * test_micro.c -- host tests for the BoltPack Micro reference code
 * (src/core/micro). EXPERIMENTAL, like the code it tests.
 *
 *   cc -I src/core -I src/core/micro test/test_micro.c src/core/micro/micro.c \
 *      src/core/boltlite.c -o test_micro && ./test_micro
 *
 * The production BoltLite decoder (src/core/boltlite.c) is linked as an
 * independent reference for the standalone decoder and the tiny encoder.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "micro.h"
#include "boltlite.h"

static int failures = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { failures++; \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* ------------------------------------------------------------ port: reading */

static const mu_u8 *in_p; static unsigned long in_n, in_pos;

unsigned mu_in_read(mu_u8 *buf, unsigned n)
{
    unsigned long left = in_n - in_pos;
    if ((unsigned long)n > left) n = (unsigned)left;
    memcpy(buf, in_p + in_pos, n);
    in_pos += n;
    return n;
}

#define MAX_ENT 16
static struct {
    char name[MU_NAME_MAX + 1]; unsigned long size; int method;
    mu_u8 *data; unsigned long len; int status; int ended;
} ent[MAX_ENT];
static int nent, cur = -1, begin_answer = MU_OUT_EXTRACT, write_calls;

int mu_out_begin(const mu_u8 *name, unsigned name_len, mu_u32 size, int method, int type)
{
    (void)type;
    if (nent >= MAX_ENT) return MU_OUT_ABORT;
    cur = nent++;
    memcpy(ent[cur].name, name, name_len); ent[cur].name[name_len] = 0;
    ent[cur].size = size; ent[cur].method = method; ent[cur].len = 0; ent[cur].status = 0xFF;
    ent[cur].ended = 0;
    ent[cur].data = (begin_answer == MU_OUT_EXTRACT && size <= 200000UL) ? (mu_u8 *)malloc(size + 1) : NULL;
    return begin_answer;
}

int mu_out_write(const mu_u8 *buf, unsigned n)
{
    write_calls++;
    if (ent[cur].data == NULL || ent[cur].len + n > ent[cur].size) return 1;
    memcpy(ent[cur].data + ent[cur].len, buf, n);
    ent[cur].len += n;
    return 0;
}

void mu_out_end(int status)
{
    ent[cur].status = status; ent[cur].ended = 1;
}

static void reset_ents(void)
{
    int i;
    for (i = 0; i < nent; i++) { free(ent[i].data); ent[i].data = NULL; }
    nent = 0; cur = -1; write_calls = 0; begin_answer = MU_OUT_EXTRACT;
}

/* ------------------------------------------------------------ port: writing */

static mu_u8 dst[600000]; static unsigned long dst_n;
static const mu_u8 *src_p; static unsigned long src_n, src_pos;

int mu_dst_write(const mu_u8 *buf, unsigned n)
{
    if (dst_n + n > sizeof dst) return 1;
    memcpy(dst + dst_n, buf, n); dst_n += n;
    return 0;
}

unsigned mu_src_read(mu_u8 *buf, unsigned n)
{
    unsigned long left = src_n - src_pos;
    if ((unsigned long)n > left) n = (unsigned)left;
    memcpy(buf, src_p + src_pos, n); src_pos += n;
    return n;
}

static mu_u8 bufA[MU_BUF_SIZE], bufB[MU_BUF_SIZE];

static int extract(const mu_u8 *a, unsigned long n)
{
    in_p = a; in_n = n; in_pos = 0;
    reset_ents();
    return mu_extract(bufA, bufB);
}

/* ---------------------------------------------------------------- test data */

static unsigned long rng = 88172645463325252UL;
static unsigned rnd(void)
{
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    return (unsigned)((rng >> 11) & 0x7FFFFFFFUL);
}

static void gen(mu_u8 *p, unsigned long n, int kind)
{
    unsigned long i;
    for (i = 0; i < n; i++) {
        switch (kind) {
        case 0: p[i] = (mu_u8)rnd(); break;                         /* random */
        case 1: p[i] = (mu_u8)((i * 7UL + (i >> 5)) & 255); break;  /* pattern */
        case 2: p[i] = (mu_u8)(i % 300 < 250 ? 0 : rnd()); break;   /* runs */
        default: p[i] = (mu_u8)("the quick brown fox jumps over a lazy dog\n"[(i + (rnd() % 3 == 0 ? rnd() % 9 : 0)) % 41]);
        }
    }
}

/* Make a whole archive with the writer. Returns the writer status. */
static int build(unsigned code, int method, int nfiles, const char **names,
                 mu_u8 **datas, unsigned long *sizes)
{
    int i, rc;
    dst_n = 0;
    rc = mu_write_begin(code);
    for (i = 0; i < nfiles && rc == MU_OK; i++) {
        src_p = datas[i]; src_n = sizes[i]; src_pos = 0;
        rc = mu_write_entry((const mu_u8 *)names[i], (unsigned)strlen(names[i]), sizes[i], method, bufA, bufB);
    }
    if (rc == MU_OK) rc = mu_write_end();
    return rc;
}

/* Decode every compressed block of an archive written by us with the
 * production decoder and compare with the source data. */
static void check_with_production(const mu_u8 *a, unsigned long n, int nfiles, mu_u8 **datas, unsigned long *sizes)
{
    unsigned long p = 10; int i;
    unsigned bs = 1U << a[6];
    static mu_u8 out[8192];
    for (i = 0; i < nfiles; i++) {
        unsigned nl = a[p]; unsigned long size, done = 0;
        p += 1 + nl;
        size = a[p] | ((unsigned long)a[p + 1] << 8) | ((unsigned long)a[p + 2] << 16) | ((unsigned long)a[p + 3] << 24);
        p += 6;
        CHECK(size == sizes[i]);
        while (done < size) {
            unsigned ol = (size - done < bs) ? (unsigned)(size - done) : bs;
            unsigned cl = a[p] | ((unsigned)a[p + 1] << 8);
            p += 2;
            if (cl < ol) {
                CHECK(boltlite_decompress(a + p, cl, out, ol, NULL) == BP_OK);
                CHECK(memcmp(out, datas[i] + done, ol) == 0);
            } else {
                CHECK(memcmp(a + p, datas[i] + done, ol) == 0);
            }
            p += cl; done += ol;
        }
        p += 2;
    }
    CHECK(a[p] == 0 && p + 1 == n);
}

/* ------------------------------------------------------------------- tests */

static const mu_u8 exA[34] = {
    0x42,0x4F,0x4C,0x54,0x01,0x01,0x0D,0x00,0x6C,0xE4,0x06,0x48,0x49,0x2E,0x54,0x58,
    0x54,0x06,0x00,0x00,0x00,0x00,0x00,0x06,0x00,0x48,0x45,0x4C,0x4C,0x4F,0x0A,0xB7,
    0xA0,0x00 };
static const mu_u8 exB[31] = {
    0x42,0x4F,0x4C,0x54,0x01,0x01,0x0D,0x00,0x6C,0xE4,0x04,0x41,0x31,0x30,0x30,0x64,
    0x00,0x00,0x00,0x01,0x00,0x05,0x00,0x01,0x41,0x07,0x7F,0x54,0x6C,0x77,0x00 };

static void test_crc_names(void)
{
    CHECK(mu_crc16(0, (const mu_u8 *)"123456789", 9) == 0x31C3);
    CHECK(mu_crc16(0, (const mu_u8 *)"", 0) == 0);
    CHECK(mu_crc16(mu_crc16(0, (const mu_u8 *)"1234", 4), (const mu_u8 *)"56789", 5) == 0x31C3);
    CHECK(mu_name_ok((const mu_u8 *)"HI.TXT", 6));
    CHECK(mu_name_ok((const mu_u8 *)"a", 1));
    CHECK(!mu_name_ok((const mu_u8 *)".", 1));
    CHECK(!mu_name_ok((const mu_u8 *)"..", 2));
    CHECK(mu_name_ok((const mu_u8 *)"...", 3));
    CHECK(!mu_name_ok((const mu_u8 *)"a/b", 3));
    CHECK(!mu_name_ok((const mu_u8 *)"a\\b", 3));
    CHECK(!mu_name_ok((const mu_u8 *)"a\nb", 3));
    CHECK(!mu_name_ok((const mu_u8 *)"a\x7f", 2));
    CHECK(mu_name_ok((const mu_u8 *)"caf\xC3\xA9", 5));                 /* e acute */
    CHECK(!mu_name_ok((const mu_u8 *)"\xC3", 1));                       /* truncated */
    CHECK(!mu_name_ok((const mu_u8 *)"\xC0\x80", 2));                   /* overlong */
    CHECK(!mu_name_ok((const mu_u8 *)"\xED\xA0\x80", 3));               /* surrogate */
    CHECK(!mu_name_ok((const mu_u8 *)"\xF4\x90\x80\x80", 4));           /* > U+10FFFF */
    CHECK(!mu_name_ok((const mu_u8 *)"\x80", 1));
    CHECK(mu_name_ok((const mu_u8 *)"\xE3\x82\xAB", 3));                /* katakana KA */
    {
        mu_u8 big[64]; memset(big, 'x', sizeof big);
        CHECK(mu_name_ok(big, 63)); CHECK(!mu_name_ok(big, 64)); CHECK(!mu_name_ok(big, 0));
    }
}

static void test_examples(void)
{
    const char *nm[1] = { "HI.TXT" };
    mu_u8 *dp[1]; unsigned long sz[1];
    mu_u8 expected[sizeof exA];

    CHECK(extract(exA, sizeof exA) == MU_OK);
    CHECK(nent == 1 && strcmp(ent[0].name, "HI.TXT") == 0 && ent[0].size == 6 && ent[0].method == 0);
    CHECK(ent[0].status == MU_OK && ent[0].len == 6 && memcmp(ent[0].data, "HELLO\n", 6) == 0);

    CHECK(extract(exB, sizeof exB) == MU_OK);
    CHECK(nent == 1 && strcmp(ent[0].name, "A100") == 0 && ent[0].size == 100 && ent[0].method == 1);
    CHECK(ent[0].status == MU_OK && ent[0].len == 100);
    {
        int i, same = 1;
        for (i = 0; i < 100; i++) if (ent[0].data[i] != 'A') same = 0;
        CHECK(same);
    }

    dp[0] = (mu_u8 *)"HELLO\n"; sz[0] = 6;
    CHECK(build(13, MU_METHOD_STORED, 1, nm, dp, sz) == MU_OK);
    memcpy(expected, exA, sizeof exA);
    expected[4] = 2U; expected[5] = 1U;
    { mu_u16 c = mu_crc16(0U, expected, 8U); expected[8] = (mu_u8)c; expected[9] = (mu_u8)(c >> 8); }
    CHECK(dst_n == sizeof exA && memcmp(dst, expected, sizeof exA) == 0);

    {
        const char *nb[1] = { "A100" }; mu_u8 a100[100];
        memset(a100, 'A', 100); dp[0] = a100; sz[0] = 100;
        CHECK(build(13, MU_METHOD_LITE, 1, nb, dp, sz) == MU_OK);
        memcpy(expected, exB, sizeof exB);
        expected[4] = 2U; expected[5] = 1U;
        { mu_u16 c = mu_crc16(0U, expected, 8U); expected[8] = (mu_u8)c; expected[9] = (mu_u8)(c >> 8); }
        CHECK(dst_n == sizeof exB && memcmp(dst, expected, sizeof exB) == 0);
    }
}

static void test_roundtrips(void)
{
    static const unsigned long sizes_t[] = { 0, 1, 7, 8, 9, 100, 511, 512, 513, 1023, 1024, 4095, 4096,
                                              4097, 8191, 8192, 8193, 16384, 20000 };
    unsigned code; int method, kind, s;
    for (code = 9; code <= 13; code++)
    for (method = 0; method <= 1; method++)
    for (kind = 0; kind < 4; kind++)
    for (s = 0; s < (int)(sizeof sizes_t / sizeof sizes_t[0]); s++) {
        unsigned long n = sizes_t[s];
        mu_u8 *d = (mu_u8 *)malloc(n + 1);
        const char *nm[2] = { "FILE.BIN", "second" };
        mu_u8 *dp[2]; unsigned long sz[2];
        int rc;
        gen(d, n, kind);
        dp[0] = d; sz[0] = n; dp[1] = d; sz[1] = n;
        rc = build(code, method, 2, nm, dp, sz);
        CHECK(rc == MU_OK);
        if (rc == MU_OK) {
            CHECK(extract(dst, dst_n) == MU_OK);
            CHECK(nent == 2);
            if (nent == 2) {
                int e;
                for (e = 0; e < 2; e++) {
                    CHECK(ent[e].status == MU_OK && ent[e].len == n);
                    CHECK(n == 0 || memcmp(ent[e].data, d, n) == 0);
                }
            }
            check_with_production(dst, dst_n, 2, dp, sz);
        }
        free(d);
    }
}

static void test_skip_unknown_version(void)
{
    mu_u8 a[64];
    /* skip mode */
    begin_answer = MU_OUT_SKIP;
    in_p = exA; in_n = sizeof exA; in_pos = 0; reset_ents(); begin_answer = MU_OUT_SKIP;
    CHECK(mu_extract(bufA, bufB) == MU_OK);
    CHECK(nent == 1 && write_calls == 0 && ent[0].ended == 0);
    reset_ents();

    /* unknown method 2: reported, skipped, next entry still extracted */
    {
        mu_u8 m[] = { 0x42,0x4F,0x4C,0x54,0x01,0x01,0x0D,0x00,0x6C,0xE4,
                      1,'X', 3,0,0,0, 2, 0, 3,0, 1,2,3, 0,0,
                      1,'Y', 2,0,0,0, 0, 0, 2,0, 9,8, 0x00,0x00, 0 };
        mu_u16 c = mu_crc16(0, (const mu_u8 *)"\x09\x08", 2);
        m[sizeof m - 3] = (mu_u8)(c & 255); m[sizeof m - 2] = (mu_u8)(c >> 8);
        CHECK(extract(m, sizeof m) == MU_ERR_UNSUPPORTED);
        CHECK(nent == 2 && ent[0].status == MU_ERR_UNSUPPORTED && ent[1].status == MU_OK &&
              ent[1].len == 2 && ent[1].data[0] == 9 && ent[1].data[1] == 8);
    }

    /* other formats and junk */
    memset(a, 0, sizeof a);
    memcpy(a, "BOLT", 4); a[4] = 7;                      /* format 7 */
    CHECK(extract(a, 32) == MU_ERR_VERSION);
    a[4] = 8;                                            /* format 8 */
    CHECK(extract(a, 32) == MU_ERR_VERSION);
    a[4] = 0x01; a[5] = 0x02;                            /* a future variant */
    CHECK(extract(a, 32) == MU_ERR_VERSION);
    memcpy(a, "BLM\x01", 4);
    CHECK(extract(a, 10) == MU_ERR_NOT_ARCHIVE);
    CHECK(extract(a, 2) == MU_ERR_NOT_ARCHIVE);
    CHECK(extract(a, 0) == MU_ERR_NOT_ARCHIVE);
    memcpy(a, exA, 10);
    CHECK(extract(a, 5) == MU_ERR_TRUNCATED);
    {   /* reserved flag bit with a correct CRC */
        mu_u8 h[11]; mu_u16 c;
        memcpy(h, exA, 10); h[7] = 1; c = mu_crc16(0, h, 8); h[8] = (mu_u8)c; h[9] = (mu_u8)(c >> 8); h[10] = 0;
        CHECK(extract(h, 11) == MU_ERR_UNSUPPORTED);
        memcpy(h, exA, 10); h[6] = 8; c = mu_crc16(0, h, 8); h[8] = (mu_u8)c; h[9] = (mu_u8)(c >> 8);
        CHECK(extract(h, 11) == MU_ERR_CORRUPT);
        h[6] = 14; c = mu_crc16(0, h, 8); h[8] = (mu_u8)c; h[9] = (mu_u8)(c >> 8);
        CHECK(extract(h, 11) == MU_ERR_CORRUPT);
    }
#if MU_BUF_CODE < 13
    CHECK(extract(exA, sizeof exA) == MU_ERR_BLOCK_SIZE);
#endif
}

static void test_mutations(void)
{
    const char *nm[3] = { "one.txt", "two", "three.bin" };
    mu_u8 *dp[3]; unsigned long sz[3] = { 3000, 0, 9000 };
    unsigned long i, n; int k, rc, ok_count = 0, crc_collisions = 0;
    static mu_u8 arch[40000], mut[40000];

    for (k = 0; k < 3; k++) { dp[k] = (mu_u8 *)malloc(sz[k] + 1); gen(dp[k], sz[k], k == 2 ? 0 : 3); }
    rc = build(12, MU_METHOD_LITE, 3, nm, dp, sz);
    CHECK(rc == MU_OK);
    n = dst_n; memcpy(arch, dst, n);
    CHECK(extract(arch, n) == MU_OK);

    /* every proper prefix is an error */
    for (i = 0; i < n; i++) {
        int r = extract(arch, i);
        CHECK(r != MU_OK);
    }
    /* every header byte flip is an error */
    for (i = 0; i < 10; i++) {
        memcpy(mut, arch, n); mut[i] ^= 0x01;
        CHECK(extract(mut, n) != MU_OK);
    }
    /* any byte flip: no crash; if accepted, the data are unchanged */
    for (i = 0; i < n; i++) {
        int bit;
        for (bit = 0; bit < 8; bit++) {
            memcpy(mut, arch, n); mut[i] ^= (mu_u8)(1 << bit);
            rc = extract(mut, n);
            if (rc == MU_OK) {
                int e; ok_count++;
                CHECK(nent == 3);
                for (e = 0; e < nent && e < 3; e++) {
                    int same = ent[e].len == sz[e] && (sz[e] == 0 || memcmp(ent[e].data, dp[e], sz[e]) == 0);
                    if (!same) {
                        /* a flipped bit in compressed data can change the output in many
                         * bits; a 16-bit CRC then misses it about once in 65,536 times.
                         * Accept only a true CRC collision, and count it. */
                        int collision = ent[e].len == sz[e] &&
                            mu_crc16(0, ent[e].data, (unsigned)ent[e].len) == mu_crc16(0, dp[e], (unsigned)sz[e]);
                        CHECK(collision);
                        crc_collisions++;
                    }
                }
            }
        }
    }
    /* only name bytes may flip without an error, plus the rare CRC-16 collision */
    CHECK(ok_count <= 8 * (7 + 3 + 9) + crc_collisions);
    printf("mutations accepted: %d (of which CRC-16 collisions: %d)\n", ok_count, crc_collisions);
    for (k = 0; k < 3; k++) free(dp[k]);
}

static void test_decoder_differential(void)
{
    int iter;
    static mu_u8 a[300], o1[400], o2[400];
    for (iter = 0; iter < 300000; iter++) {
        unsigned n = 1 + rnd() % 40, dl = 1 + rnd() % 200, i;
        int r1, r2;
        for (i = 0; i < n; i++) {
            unsigned v = rnd();
            a[i] = (mu_u8)((v & 3) == 0 ? 0xFF : (v & 3) == 1 ? 0x00 : (v >> 8));
        }
        memset(o1, 0, sizeof o1); memset(o2, 0, sizeof o2);
        r1 = mu_lite_decode(a, n, o1, dl);
        r2 = boltlite_decompress(a, n, o2, dl, NULL);
        CHECK((r1 == MU_OK) == (r2 == BP_OK));
        if (r1 == MU_OK && r2 == BP_OK) CHECK(memcmp(o1, o2, dl) == 0);
    }
}

static void test_encoder_against_production(void)
{
    int kind, iter;
    static mu_u8 d[8192], c[8192], o[8192], pc[BOLTLITE_COMPRESS_BOUND(8192U)];
    static mu_u8 work[BOLTLITE_WORK_SIZE];
    unsigned long total_micro = 0, total_prod = 0;
    for (kind = 0; kind < 4; kind++)
    for (iter = 0; iter < 60; iter++) {
        unsigned n = 8 + rnd() % 8185, cl;
        gen(d, n, kind);
        cl = mu_lite_encode(d, n, c);
        if (cl != 0) {
            CHECK(cl < n);
            CHECK(boltlite_decompress(c, cl, o, n, NULL) == BP_OK && memcmp(o, d, n) == 0);
            CHECK(mu_lite_decode(c, cl, o, n) == MU_OK && memcmp(o, d, n) == 0);
            total_micro += cl;
        } else {
            total_micro += n;
        }
        {
            unsigned long pl = boltlite_compress(d, n, pc, work);
            total_prod += (pl > 0 && pl < n) ? pl : n;
        }
    }
    printf("encoder size, tiny vs production over random test blocks: %lu vs %lu bytes\n",
           total_micro, total_prod);
}

int main(void)
{
    test_crc_names();
    test_examples();
    test_roundtrips();
    test_skip_unknown_version();
    test_mutations();
    test_decoder_differential();
    test_encoder_against_production();
    reset_ents();
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
