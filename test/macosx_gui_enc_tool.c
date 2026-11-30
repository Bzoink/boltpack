/*
 * The plain-C part of the encrypting macOS GUI (src/frontend/macosx_gui/gui_enc_mac.h) as a command line tool, so it can be built
 * and tested on any POSIX host: the Cocoa side (main.m) cannot.  Same commands and output as test/linux_gui_enc_fixture.cpp, so
 * test/check_linux_gui_enc.py runs against it (--no-gui --no-netx):
 *
 *   tool create ARCHIVE INPUT KIND SECRETFILE [METHOD]   an encrypted archive with the one file INPUT (KIND: pw or key)
 *   tool list ARCHIVE KIND SECRETFILE | test ... | info ... | x ARCHIVE OUTDIR KIND SECRETFILE
 *   tool secrets ARCHIVE_A PWFILE_A PWFILE_B             the secret of the archive on screen survives a Create that is cancelled
 *
 * A password file holds the typed text (UTF-8, no line ending); a key file the key as 64 hex digits.
 */
#include <stdlib.h>
#include <errno.h>
#include <sys/stat.h>
#include "compress.h"
#include "gui_enc_mac.h"

static long f_read(void *h, void *b, bp_uint32 n) { return (long)fread(b, 1, n, (FILE *)h); }
static long f_write(void *h, const void *b, bp_uint32 n) { return (long)fwrite(b, 1, n, (FILE *)h); }
static int f_seek(void *h, bp_off_t o, int w) { return fseeko((FILE *)h, (off_t)o, w); }
static bp_off_t f_tell(void *h) { return (bp_off_t)ftello((FILE *)h); }
static bp_io_t make_io(FILE *fp)
{
    bp_io_t io;
    io.read = f_read; io.write = f_write; io.seek = f_seek; io.tell = f_tell; io.handle = fp;
    return io;
}

static int read_secret(const char *kind, const char *file)
{
    if (strcmp(kind, "key") == 0) return bpm_load_key_file(file) == 0;
    {
        char text[2048];
        size_t n;
        FILE *f = fopen(file, "rb");
        if (!f) return 0;
        n = fread(text, 1, sizeof text - 1, f);
        fclose(f);
        text[n] = '\0';
        return bpm_set_password(text) == 0;
    }
}

static int list_cb(const bp_entry_t *e, void *ud)
{
    (void)ud;
    if (e->entry_type == BP_TYPE_META || e->entry_type == BP_TYPE_RSRC) return 0;
    printf("entry %s %.0f\n", e->name, (double)e->original_size.lo + (double)e->original_size.hi * 4294967296.0);
    return 0;
}

static void test_cb(const bp_entry_t *e, int result, void *ud)
{
    (void)e;
    if (result != BP_OK) *(int *)ud = result;
}

static char g_outdir[4096];

static bp_io_t *x_open(const bp_entry_t *e, void *ud)
{
    static bp_io_t io;
    char path[8192];
    FILE *f;
    (void)ud;
    if (e->entry_type != BP_TYPE_DATA) return NULL;
    snprintf(path, sizeof path, "%s/%s", g_outdir, e->name);
    f = fopen(path, "wb");
    if (!f) return NULL;
    io = make_io(f);
    return &io;
}

static int x_done(const bp_entry_t *e, bp_io_t *out, int status, void *ud)
{
    (void)e; (void)ud;
    if (out != NULL && out->handle != NULL) fclose((FILE *)out->handle);
    return status;
}

/* The secret of the archive on screen (A) is put aside while a Create replaces it with the new archive's (B), and comes back if the Create
 * does not end in opening the new archive; keep_only_for keeps a secret for its own archive only. */
static int secrets_selftest(const char *archive_a, const char *pw_a, const char *pw_b)
{
    FILE *fp;
    bp_io_t io;
    bpm_secret_t keep;
    int fails = 0, rc;
    fp = fopen(archive_a, "rb");
    if (!fp) return 3;
    io = make_io(fp);
    if (!read_secret("pw", pw_a)) return 3;
    bpm_secret_aside(&keep);
    if (!read_secret("pw", pw_b)) return 3;                 /* the new archive's secret replaces A's */
    rc = bpm_list(&io, list_cb, NULL);
    if (rc != BP_ERR_PASSWORD) { printf("FAIL B opens A (%d)\n", rc); fails++; }
    bpm_secret_back(&keep, 1);                              /* the Create was cancelled */
    rc = bpm_list(&io, list_cb, NULL);
    if (rc != BP_OK) { printf("FAIL A's secret did not come back (%d)\n", rc); fails++; }
    if (keep.have || keep.len != 0) { printf("FAIL the copy was not wiped\n"); fails++; }
    bpm_secret_aside(&keep);
    if (!read_secret("pw", pw_b)) return 3;
    bpm_secret_back(&keep, 0);                              /* the new archive was opened */
    rc = bpm_list(&io, list_cb, NULL);
    if (rc != BP_ERR_PASSWORD) { printf("FAIL released: A still opens (%d)\n", rc); fails++; }
    bpm_secret_set_path("/tmp/x.bolt");
    bpm_secret_keep_only_for("/tmp/x.bolt");
    if (!g_bpm_sec.have) { printf("FAIL kept secret was dropped for its own path\n"); fails++; }
    bpm_secret_keep_only_for("/tmp/y.bolt");
    if (g_bpm_sec.have) { printf("FAIL secret kept for another archive\n"); fails++; }
    fclose(fp);
    printf("secrets: %d failed\n", fails);
    return fails ? 1 : 0;
}

int main(int argc, char **argv)
{
    int rc = 2;
    if (argc == 5 && strcmp(argv[1], "secrets") == 0) return secrets_selftest(argv[2], argv[3], argv[4]);
    if (argc < 5) return 2;
    bp_compress_init();
    if (strcmp(argv[1], "create") == 0 && argc >= 6) {
        FILE *in = fopen(argv[3], "rb"), *out = fopen(argv[2], "w+b");
        bp_io_t iio, oio;
        bp_archive_t ar;
        struct stat st;
        const char *base = strrchr(argv[3], '/');
        int method = argc > 6 ? atoi(argv[6]) : BP_METHOD_BOLTLZ;
        if (!in || !out || stat(argv[3], &st) != 0 || !read_secret(argv[4], argv[5])) return 3;
        iio = make_io(in);
        oio = make_io(out);
        memset(&ar, 0, sizeof ar);
        base = base ? base + 1 : argv[3];
        rc = bpm_open_writer(&oio, method, method == BP_METHOD_BOLTLZ ? 2 : (method == BP_METHOD_FLUFF ? 6 : 0), 0);
        if (rc == BP_OK)
            rc = bp_archive_add_entry_ex(&ar, base, BP_TYPE_DATA, BP_OS_MACOSX, &iio, bp_off_to_u64((bp_off_t)st.st_size),
                                         bp_off_to_u64((bp_off_t)st.st_mtime), BP_ENTRY_FLAG_MTIME_VALID);
        if (rc == BP_OK) rc = bpm_finalize(&ar);
        bpm_writer_abandon();
        if (fclose(out) != 0 && rc == BP_OK) rc = BP_ERR_IO;
        fclose(in);
    } else if (strcmp(argv[1], "list") == 0 || strcmp(argv[1], "test") == 0 || strcmp(argv[1], "info") == 0) {
        FILE *fp = fopen(argv[2], "rb");
        bp_io_t io;
        if (!fp || !read_secret(argv[3], argv[4])) return 3;
        io = make_io(fp);
        if (strcmp(argv[1], "list") == 0) rc = bpm_list(&io, list_cb, NULL);
        else if (strcmp(argv[1], "test") == 0) {
            int bad = BP_OK;
            rc = bpm_test_progress(&io, test_cb, &bad, NULL, NULL);
            if (rc == BP_OK) rc = bad;
        } else {
            bp_archive_info_t info;
            memset(&info, 0, sizeof info);
            rc = bpm_info(&io, &info);
            if (rc == BP_OK)
                printf("version=%u entries=%lu dirs=%lu sidecars=0 orig=%.0f comp=%.0f\n", (unsigned)info.version, (unsigned long)info.entry_count,
                       (unsigned long)info.dir_count, (double)info.total_original.lo + (double)info.total_original.hi * 4294967296.0,
                       (double)info.total_compressed.lo + (double)info.total_compressed.hi * 4294967296.0);
        }
        fclose(fp);
    } else if (strcmp(argv[1], "x") == 0 && argc >= 6) {
        FILE *fp = fopen(argv[2], "rb");
        bp_io_t io;
        if (!fp || !read_secret(argv[4], argv[5])) return 3;
        snprintf(g_outdir, sizeof g_outdir, "%s", argv[3]);
        io = make_io(fp);
        rc = bpm_extract_all_ex(&io, x_open, x_done, NULL, NULL);
        fclose(fp);
    }
    fprintf(stderr, "result: %d\n", rc);
    bpm_secret_wipe();
    return rc == BP_OK ? 0 : 1;
}
