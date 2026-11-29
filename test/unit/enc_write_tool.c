/*
 * enc_write_tool -- a command-line driver for the format 8 writer (src/core/archiver_enc.c), for the
 * comparison with the Python oracle (test/check_enc_writer.py).  The writer's entropy comes from a file of
 * 32-byte values (one hex line per sealed frame), taken by the test hook of bp_frame_seal, so that the bytes
 * are exactly those of the oracle's fixtures.
 *
 *   enc_write_tool OUT [--aead N] [--kdf N] [--norm N] [--m N] [--t N] [--lanes N] [--secret HEX] [--salt HEX]
 *                      [--set-id DEC] [--efile PATH] [--ctr0 N] [--chunk-limit N] [--block-size N]
 *                      [--creator A,B,C,D]
 *                      [--entry NAME_HEX BS TYPE PLATFORM MTIME FLAGS pattern SIZE SEED | hex DATA_HEX]...
 *
 * Prints "STATUS name" (the status of the last failing call, or OK).  Test builds only.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "archiver_enc.h"

static unsigned char (*g_E)[32];
static unsigned long g_nE, g_iE;

static int E_hook(bp_uint8 E[32])
{
    if (g_iE >= g_nE) return -1;
    memcpy(E, g_E[g_iE++], 32);
    return 0;
}

typedef struct { FILE *f; } fio_t;
static long w_write(void *h, const void *buf, bp_uint32 n) { return (long)fwrite(buf, 1, n, ((fio_t *)h)->f); }

typedef struct { const unsigned char *p; unsigned long n, pos; } mem_t;
static long m_read(void *h, void *buf, bp_uint32 n)
{
    mem_t *m = (mem_t *)h;
    if (m->pos + n > m->n) return -1;
    memcpy(buf, m->p + m->pos, n);
    m->pos += n;
    return (long)n;
}

static unsigned hexval(int c) { return (unsigned)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10); }
static unsigned char *unhex(const char *s, unsigned long *n)
{
    unsigned long i, len = strlen(s) / 2;
    unsigned char *b = (unsigned char *)malloc(len + 1);
    for (i = 0; i < len; i++) b[i] = (unsigned char)(hexval(s[2 * i]) << 4 | hexval(s[2 * i + 1]));
    b[len] = 0;
    *n = len;
    return b;
}

static const char *status_name(int rc)
{
    switch (rc) {
    case BP_OK: return "OK";
    case BP_ERR_IO: return "IO";
    case BP_ERR_NOMEM: return "NOMEM";
    case BP_ERR_CORRUPT: return "CORRUPT";
    case BP_ERR_OVERFLOW: return "OVERFLOW";
    case BP_ERR_NAME_TOO_LONG: return "NAME_TOO_LONG";
    case BP_ERR_INVALID_ARG: return "INVALID_ARG";
    case BP_ERR_UNSUPPORTED_CIPHER: return "UNSUPPORTED_CIPHER";
    case BP_ERR_ENTROPY: return "ENTROPY";
    case BP_ERR_KEY_BUDGET: return "KEY_BUDGET";
    default: return "UNKNOWN";
    }
}

int main(int argc, char **argv)
{
    bp_enc_create_t cp;
    bp_enc_writer_t *w = NULL;
    bp_io_t out;
    fio_t fo;
    unsigned char *secret = NULL, *salt = NULL;
    unsigned long n, ctr0 = 0;
    const char *efile = NULL;
    int rc = BP_OK, i, first_err = BP_OK, use_hook = 1;
    FILE *f;

    if (argc < 2) { fprintf(stderr, "usage: enc_write_tool OUT options...\n"); return 2; }
    memset(&cp, 0, sizeof cp);
    cp.aead = BP_SUITE_S2;
    for (i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--aead")) cp.aead = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--kdf")) cp.kdf = (bp_uint8)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--norm")) cp.norm_version = (bp_uint8)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--m")) cp.m_cost_kib = (bp_uint32)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--t")) cp.t_cost = (bp_uint16)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--lanes")) cp.lanes = (bp_uint8)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--secret")) { secret = unhex(argv[++i], &n); cp.secret = secret; cp.secret_len = (bp_uint32)n; }
        else if (!strcmp(argv[i], "--salt")) { salt = unhex(argv[++i], &n); cp.salt = salt; }
        else if (!strcmp(argv[i], "--set-id")) { unsigned long long v = strtoull(argv[++i], NULL, 10); cp.set_id.lo = (bp_uint32)(v & 0xFFFFFFFFUL); cp.set_id.hi = (bp_uint32)(v >> 32); }
        else if (!strcmp(argv[i], "--efile")) efile = argv[++i];
        else if (!strcmp(argv[i], "--no-hook")) use_hook = 0;
        else if (!strcmp(argv[i], "--ctr0")) ctr0 = strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--chunk-limit")) cp.chunk_limit = (bp_uint32)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--block-size")) cp.block_size = (bp_uint32)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--creator")) { unsigned a, b, c, d; sscanf(argv[++i], "%u,%u,%u,%u", &a, &b, &c, &d); cp.creator[0] = (bp_uint8)a; cp.creator[1] = (bp_uint8)b; cp.creator[2] = (bp_uint8)c; cp.creator[3] = (bp_uint8)d; }
        else if (!strcmp(argv[i], "--entry")) break;
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    if (efile != NULL) {
        char line[200];
        FILE *ef = fopen(efile, "r");
        unsigned long cap = 0;
        if (ef == NULL) return 2;
        while (fgets(line, sizeof line, ef)) {
            unsigned long m;
            unsigned char *b;
            if (g_nE == cap) { cap = cap ? cap * 2 : 1024; g_E = (unsigned char (*)[32])realloc(g_E, cap * 32); }
            b = unhex(line, &m);
            if (m >= 32) memcpy(g_E[g_nE++], b, 32);
            free(b);
        }
        fclose(ef);
    }
    if (use_hook) bp_test_E_hook = E_hook;
    bp_test_ctr_set((bp_uint32)ctr0, 0);

    f = fopen(argv[1], "wb");
    if (f == NULL) return 2;
    fo.f = f;
    memset(&out, 0, sizeof out);
    out.write = w_write;
    out.handle = &fo;
    rc = bp_enc_create(&w, &out, &cp);
    if (rc != BP_OK) first_err = rc;
    for (; rc == BP_OK && i < argc; ) {
        unsigned char *name;
        unsigned long nl, bs, mtime, size = 0, seed = 0, dl = 0;
        unsigned type, platform, flags;
        unsigned char *data = NULL, *gen = NULL;
        mem_t mem;
        bp_io_t in;
        if (strcmp(argv[i], "--entry") != 0 || i + 8 >= argc) { fprintf(stderr, "bad --entry\n"); return 2; }
        name = unhex(argv[i + 1], &nl);
        bs = strtoul(argv[i + 2], NULL, 10);
        type = (unsigned)atoi(argv[i + 3]);
        platform = (unsigned)atoi(argv[i + 4]);
        mtime = strtoul(argv[i + 5], NULL, 10);
        flags = (unsigned)atoi(argv[i + 6]);
        if (!strcmp(argv[i + 7], "pattern")) {
            unsigned long k;
            size = strtoul(argv[i + 8], NULL, 10);
            seed = strtoul(argv[i + 9], NULL, 10);
            gen = (unsigned char *)malloc(size ? size : 1);
            for (k = 0; k < size; k++) gen[k] = (unsigned char)((seed + k * 131UL + (k >> 8) * 7UL) & 255UL);
            data = gen;
            i += 10;
        } else {
            data = unhex(argv[i + 8], &dl);
            size = dl;
            gen = data;
            i += 9;
        }
        mem.p = data; mem.n = size; mem.pos = 0;
        memset(&in, 0, sizeof in);
        in.read = m_read;
        in.handle = &mem;
        rc = bp_enc_set_block_size(w, (bp_uint32)bs != 0 ? (bp_uint32)bs : 1U);
        if (rc == BP_OK) {
            bp_uint64 fs;
            fs.lo = (bp_uint32)size; fs.hi = 0;
            { bp_uint64 mt; mt.lo = (bp_uint32)mtime; mt.hi = 0; rc = bp_enc_add_entry(w, (const char *)name, (bp_uint8)type, (bp_uint8)platform, size ? &in : NULL, fs, mt, (bp_uint16)flags); }
        }
        free(name);
        free(gen);
        if (rc != BP_OK && first_err == BP_OK) first_err = rc;
    }
    if (rc == BP_OK) rc = bp_enc_finalize(w);
    if (rc != BP_OK && first_err == BP_OK) first_err = rc;
    bp_enc_close(w);
    fclose(f);
    free(secret);
    free(salt);
    printf("STATUS %s\n", status_name(first_err));
    return 0;
}
