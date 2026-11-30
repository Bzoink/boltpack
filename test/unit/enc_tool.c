/*
 * enc_tool -- a command-line driver for the format 8 reader (src/core/archiver_enc.c), for the
 * comparison with the Python oracle test/bp8_bytes.py (test/check_enc_reader.py).
 *
 *   enc_tool MODE SECRET FILE...
 *
 * MODE is list, info, test or extract (the format 8 reader); with -DENC_TOOL_ANY also any-list, any-info, any-test,
 * any-extract (the dispatcher of archive_any.h; any-...-plain also allows an unencrypted archive although a secret was
 * given) and v7-list, v7-info, v7-test, v7-extract (the format 7 reader, for comparison).  SECRET is the key or password bytes in hex, or "-" for none.
 * The FILEs are the volume files of one set, in any order.  A file whose header cannot be read is
 * given the number of its position, so that damaged volumes still reach the reader.
 *
 * Output, one line each (names in hex):
 *   ENTRY name orig comp method type platform mtime flags checksum volume offset header_size
 *   DATA  name length crc32          (extract: the payload as delivered, after the entry verified)
 *   TEST  name status                (test)
 *   INFO  set_id volumes entries revision chunks kdf aead total_orig total_comp last_size
 *   STATUS name                      (always last)
 *
 * Test builds only (it links the crypto layer with BP_CRYPTO_TESTING for symmetry with crypto_tool).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "archiver_enc.h"
#ifdef ENC_TOOL_ANY
#include "archive_any.h"
#endif

#define MAXV 1100

typedef struct {
    FILE *f;
} fileio_t;

static long f_read(void *h, void *buf, bp_uint32 n)
{
    return (long)fread(buf, 1, n, ((fileio_t *)h)->f);
}

static long f_write(void *h, const void *buf, bp_uint32 n)
{
    (void)h; (void)buf;
    return (long)n;
}

static int f_seek(void *h, bp_off_t off, int origin)
{
    return fseek(((fileio_t *)h)->f, (long)off, origin == 0 ? SEEK_SET : origin == 1 ? SEEK_CUR : SEEK_END);
}

static bp_off_t f_tell(void *h)
{
    return (bp_off_t)ftell(((fileio_t *)h)->f);
}

static struct {
    const char *path;
    int number;
    int last;
} g_files[MAXV];
static int g_nfiles;

static bp_io_t g_io;
static fileio_t g_fio;

static bp_io_t *src_open(void *user, bp_uint16 number, int reason)
{
    int i, want = -1;
    FILE *f;
    (void)user;
    if (reason != BP_OK) return NULL;   /* a rejected stream: give up (an interactive frontend would ask for another volume) */
    if (number == BP_VOLUME_LAST_REQUEST) {
        for (i = 0; i < g_nfiles; i++) if (g_files[i].last) { want = i; break; }
        if (want < 0) {
            int best = -1;
            for (i = 0; i < g_nfiles; i++) if (g_files[i].number > best) { best = g_files[i].number; want = i; }
        }
    } else {
        for (i = 0; i < g_nfiles; i++) if (g_files[i].number == (int)number) { want = i; break; }
    }
    if (want < 0) return NULL;
    f = fopen(g_files[want].path, "rb");
    if (f == NULL) return NULL;
    g_fio.f = f;
    g_io.read = f_read;
    g_io.write = f_write;
    g_io.seek = f_seek;
    g_io.tell = f_tell;
    g_io.handle = &g_fio;
    return &g_io;
}

static void src_close(void *user, bp_io_t *io)
{
    (void)user;
    if (io != NULL && ((fileio_t *)io->handle)->f != NULL) {
        fclose(((fileio_t *)io->handle)->f);
        ((fileio_t *)io->handle)->f = NULL;
    }
}

static void phex(const void *p, unsigned n)
{
    const unsigned char *b = (const unsigned char *)p;
    unsigned i;
    if (n == 0) { printf("-"); return; }
    for (i = 0; i < n; i++) printf("%02x", b[i]);
}

static const char *status_name(int rc)
{
    switch (rc) {
    case BP_OK: return "OK";
    case BP_ERR_IO: return "IO";
    case BP_ERR_NOMEM: return "NOMEM";
    case BP_ERR_MAGIC: return "NOT_ARCHIVE";
    case BP_ERR_VERSION: return "VERSION";
    case BP_ERR_CHECKSUM: return "CHECKSUM";
    case BP_ERR_CORRUPT: return "CORRUPT";
    case BP_ERR_TRUNCATED: return "TRUNCATED";
    case BP_ERR_OVERFLOW: return "OVERFLOW";
    case BP_ERR_UNSUPPORTED_METHOD: return "UNSUPPORTED_METHOD";
    case BP_ERR_ABORTED: return "ABORTED";
    case BP_ERR_INVALID_ARG: return "INVALID_ARG";
    case BP_ERR_PARTIAL: return "PARTIAL";
    case BP_ERR_VOLUME: return "VOLUME";
    case BP_ERR_PASSWORD: return "PASSWORD";
    case BP_ERR_UNSUPPORTED_CIPHER: return "UNSUPPORTED_CIPHER";
    case BP_ERR_NOT_ENCRYPTED: return "NOT_ENCRYPTED";
    case BP_ERR_ENTROPY: return "ENTROPY";
    case BP_ERR_KEY_BUDGET: return "KEY_BUDGET";
    default: return "UNKNOWN";
    }
}

static unsigned hexval(int c)
{
    return (unsigned)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
}

static void pu64(bp_uint64 v)
{
    printf("%llu", ((unsigned long long)v.hi << 32) | v.lo);
}

static int list_cb(const bp_entry_t *e, void *user)
{
    (void)user;
    printf("ENTRY ");
    phex(e->name, e->name_len);
    printf(" ");
    pu64(e->original_size); printf(" ");
    pu64(e->compressed_size);
    printf(" %u %u %u ", e->method, e->entry_type, e->platform);
    pu64(e->mtime);
    printf(" %u %lu %u ", e->flags, (unsigned long)e->checksum, e->volume);
    pu64(e->offset);
    printf(" %u\n", e->header_size);
    return 0;
}

/* extract: count and checksum the payload as it is written, report it when the entry is done */
typedef struct {
    unsigned long len;
    unsigned long crc;
} sink_t;

static sink_t g_sink;
static bp_io_t g_out;

static unsigned long crc32_update(unsigned long crc, const unsigned char *p, unsigned n)
{
    static unsigned long table[256];
    static int ready;
    unsigned i;
    if (!ready) {
        unsigned long c;
        unsigned k, m;
        for (m = 0; m < 256; m++) {
            c = m;
            for (k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320UL ^ (c >> 1)) : (c >> 1);
            table[m] = c;
        }
        ready = 1;
    }
    crc = ~crc & 0xFFFFFFFFUL;
    for (i = 0; i < n; i++) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc & 0xFFFFFFFFUL;
}

static long sink_write(void *h, const void *buf, bp_uint32 n)
{
    sink_t *s = (sink_t *)h;
    s->len += n;
    s->crc = crc32_update(s->crc, (const unsigned char *)buf, n);
    return (long)n;
}

static bp_io_t *open_cb(const bp_entry_t *e, void *user)
{
    (void)e; (void)user;
    g_sink.len = 0;
    g_sink.crc = 0;
    g_out.read = NULL;
    g_out.write = sink_write;
    g_out.seek = NULL;
    g_out.tell = NULL;
    g_out.handle = &g_sink;
    return &g_out;
}

static int done_cb(const bp_entry_t *e, bp_io_t *out, int status, void *user)
{
    (void)out; (void)user;
    printf("DATA ");
    phex(e->name, e->name_len);
    printf(" %lu %lu %s\n", g_sink.len, g_sink.crc, status_name(status));
    return BP_OK;
}

static void test_cb(const bp_entry_t *e, int result, void *user)
{
    (void)user;
    printf("TEST ");
    phex(e->name, e->name_len);
    printf(" %s\n", status_name(result));
}

int main(int argc, char **argv)
{
    bp_volume_source_t src;
    bp_enc_params_t par;
    unsigned char secret[1024];
    int rc = BP_ERR_INVALID_ARG, i;

    if (argc < 4) {
        fprintf(stderr, "usage: enc_tool list|info|test|extract SECRET_HEX|- FILE...\n");
        return 2;
    }
    memset(&par, 0, sizeof par);
    if (strcmp(argv[2], "-") != 0) {
        size_t n = strlen(argv[2]) / 2;
        if (n > sizeof secret) return 2;
        for (i = 0; (size_t)i < n; i++) secret[i] = (unsigned char)(hexval(argv[2][2 * i]) << 4 | hexval(argv[2][2 * i + 1]));
        par.secret = secret;
        par.secret_len = (bp_uint32)n;
    }
    for (i = 3; i < argc && g_nfiles < MAXV; i++) {
        FILE *f = fopen(argv[i], "rb");
        unsigned char h[32], t[32];
        g_files[g_nfiles].path = argv[i];
        g_files[g_nfiles].number = g_nfiles;
        g_files[g_nfiles].last = 0;
        if (f != NULL) {
            if (fread(h, 1, 32, f) == 32 && memcmp(h, "BOLT", 4) == 0) g_files[g_nfiles].number = h[16] | (h[17] << 8);
            if (fseek(f, -32, SEEK_END) == 0 && fread(t, 1, 32, f) == 32 && memcmp(t + 28, "BVOL", 4) == 0)
                g_files[g_nfiles].last = (t[10] & 1) != 0;
            fclose(f);
        }
        g_nfiles++;
    }
    memset(&src, 0, sizeof src);
    src.open = src_open;
    src.close = src_close;
    if (strcmp(argv[1], "list") == 0) {
        rc = bp_enc_list_volumes(&src, &par, list_cb, NULL);
    } else if (strcmp(argv[1], "info") == 0) {
        bp_enc_info_t info;
        rc = bp_enc_info_volumes(&src, &par, &info);
        if (rc == BP_OK) {
            printf("INFO ");
            pu64(info.set_id);
            printf(" %u %lu %lu %lu %u %u ", info.volume_count, (unsigned long)info.entry_count, (unsigned long)info.revision,
                   (unsigned long)info.table_chunks, info.kdf, info.aead);
            pu64(info.total_original); printf(" ");
            pu64(info.total_compressed); printf(" ");
            pu64(info.last_volume_size);
            printf("\n");
        }
    } else if (strcmp(argv[1], "test") == 0) {
        rc = bp_enc_test_volumes(&src, &par, test_cb, NULL, NULL, NULL);
    } else if (strcmp(argv[1], "extract") == 0) {
        rc = bp_enc_extract_volumes(&src, &par, open_cb, done_cb, NULL, NULL);
    } else if (strcmp(argv[1], "thrice") == 0) {
        /* what a command line does: a listing, an info and an extraction of one set in one process; the key derivation must run once */
        bp_enc_info_t info;
        rc = bp_enc_list_volumes(&src, &par, list_cb, NULL);
        if (rc == BP_OK) rc = bp_enc_info_volumes(&src, &par, &info);
        if (rc == BP_OK) rc = bp_enc_extract_volumes(&src, &par, open_cb, done_cb, NULL, NULL);
        printf("KDFRUNS %u\n", bp_enc_test_kdf_runs());
        bp_enc_forget_keys();
    }
#ifdef ENC_TOOL_ANY
    else if (!strncmp(argv[1], "any-", 4) || !strncmp(argv[1], "v7-", 3)) {
        bp_any_params_t ap;
        int any = !strncmp(argv[1], "any-", 4);
        const char *m = argv[1] + (any ? 4 : 3);
        memset(&ap, 0, sizeof ap);
        ap.secret = par.secret;
        ap.secret_len = par.secret_len;
        ap.allow_plaintext = strstr(argv[1], "-plain") != NULL;
        if (!strncmp(m, "list", 4)) rc = any ? bp_any_list_volumes(&src, &ap, list_cb, NULL) : bp_archive_list_volumes(&src, list_cb, NULL);
        else if (!strncmp(m, "test", 4)) rc = any ? bp_any_test_volumes(&src, &ap, test_cb, NULL, NULL, NULL) : bp_archive_test_volumes(&src, test_cb, NULL, NULL, NULL);
        else if (!strncmp(m, "extract", 7)) rc = any ? bp_any_extract_volumes(&src, &ap, open_cb, done_cb, NULL, NULL) : bp_archive_extract_volumes(&src, open_cb, done_cb, NULL, NULL);
        else if (!strncmp(m, "info", 4)) {
            bp_archive_info_t ai;
            bp_uint32 sc = 0;
            rc = any ? bp_any_info_volumes(&src, &ap, &ai, &sc) : bp_archive_info_volumes(&src, &ai, &sc);
            if (rc == BP_OK) {
                printf("INFO2 %u %u %lu %lu ", ai.version, ai.volume_count, (unsigned long)ai.entry_count, (unsigned long)ai.dir_count);
                pu64(ai.total_original); printf(" "); pu64(ai.set_id); printf(" %lu\n", (unsigned long)sc);
            }
        }
    }
#endif
    printf("STATUS %s\n", status_name(rc));
    return 0;
}
