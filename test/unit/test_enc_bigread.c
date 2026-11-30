/*
 * test_enc_bigread.c -- the encrypted writer never asks for more input than it can hold, whatever the file size.
 *
 * A review found that for a file of 4 GiB or more (the high word of the remaining size nonzero) the BoltLite/BoltLZ path asked its
 * input for the *low word* of the size instead of the space left in its block buffer, a heap overflow.  Reading 4 GiB is too slow for
 * a test, so this one claims a 5 GiB file whose reader records the largest request it gets and then fails: the largest request must be
 * at most the block size, for every method (and the Fluff and stored paths, which never had the problem).
 *
 * usage: test_enc_bigread        (build with -DBP_ENC_CODECS and the codec sources, as run_crypto_tests.sh does)
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "archiver_enc.h"

static bp_uint32 g_max_req;
static int g_calls;

static long out_write(void *h, const void *buf, bp_uint32 n) { (void)h; (void)buf; return (long)n; }

static long in_read(void *h, void *buf, bp_uint32 n)
{
    (void)h;
    if (n > g_max_req) g_max_req = n;
    if (g_calls++ > 0) return -1;                 /* one block, then an error: the writer must stop with BP_ERR_IO */
    memset(buf, 0, n);
    return (long)n;
}

int main(void)
{
    static const bp_uint8 key[32] = { 1, 2, 3 };
    const bp_uint8 methods[4] = { BP_METHOD_STORED, BP_METHOD_BOLTLITE, BP_METHOD_BOLTLZ, BP_METHOD_FLUFF };
    unsigned m, fails = 0;
    bp_uint32 bs = 4096;

    for (m = 0; m < 4; m++) {
        bp_enc_create_t p;
        bp_enc_writer_t *w = NULL;
        bp_io_t out, in;
        bp_uint64 size;
        int rc;

        memset(&p, 0, sizeof p);
        p.aead = BP_SUITE_S2; p.kdf = BP_KDF_NONE; p.secret = key; p.secret_len = 32; p.block_size = bs;
        memset(&out, 0, sizeof out);
        out.write = out_write;
        rc = bp_enc_create(&w, &out, &p);
        if (rc == BP_OK) rc = bp_enc_set_method(w, methods[m], 0);
        if (rc != BP_OK) { printf("FAIL method %u: setup status %d\n", m, rc); fails++; continue; }
        memset(&in, 0, sizeof in);
        in.read = in_read;
        size.hi = 1; size.lo = 0x40000000UL;        /* 5 GiB */
        g_max_req = 0; g_calls = 0;
        rc = bp_enc_add_entry(w, "big", BP_TYPE_DATA, BP_OS_LINUX, &in, size, bp_u64_from_u32(0), 0);
        if (rc != BP_ERR_IO) { printf("FAIL method %u: expected BP_ERR_IO, got %d\n", m, rc); fails++; }
        if (g_max_req > bs) { printf("FAIL method %u: asked its input for %lu bytes with %lu-byte blocks\n", m, (unsigned long)g_max_req, (unsigned long)bs); fails++; }
        bp_enc_close(w);
    }
    {   /* the entry_count bound of a table_size is table_size / 66 in 64 bits, saturated at 2^32 - 1 (a review found it applied only below 4 GiB) */
        static const bp_uint32 his[] = { 0, 1, 2, 5, 30, 64, 65, 66, 67, 100, 0x7FFFFFFFUL, 0xFFFFFFFFUL };
        static const bp_uint32 los[] = { 0, 1, 65, 66, 67, 0x12345678UL, 0x7FFFFFFFUL, 0xFFFFFFFFUL };
        unsigned a, b;
        for (a = 0; a < sizeof his / sizeof his[0]; a++)
            for (b = 0; b < sizeof los / sizeof los[0]; b++) {
                unsigned long long v = ((unsigned long long)his[a] << 32) | los[b], q = v / 66ULL;
                bp_uint32 want = q > 0xFFFFFFFFULL ? 0xFFFFFFFFUL : (bp_uint32)q;
                if (bp_enc_test_max_entries(his[a], los[b]) != want) {
                    printf("FAIL entry bound for table_size %lu:%lu\n", (unsigned long)his[a], (unsigned long)los[b]);
                    fails++;
                }
            }
    }
    printf("test_enc_bigread: %u failed\n", fails);
    return fails ? 1 : 0;
}
