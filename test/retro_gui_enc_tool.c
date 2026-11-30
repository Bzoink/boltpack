/*
 * The plain-C half of the encrypting Amiga and Atari GUIs (src/frontend/common/gui_enc_retro.h) as a command line tool, built for
 * a Linux host (tested with test/check_linux_gui_enc.py --keys-only) and for the 68000 (run in Hatari and FS-UAE by
 * test/check_retro_gui_enc.py).  Key file only (suite S2); no OS random source, as on those machines: an archive can be made only
 * after "entropy FILE" (or the environment variable BPR_ENTROPY_FILE) has named a file of random bytes, which is what the GUIs ask
 * the user for when bpr_open_writer returns BP_ERR_ENTROPY.
 *
 *   tool create ARCHIVE INPUT key KEYFILE [METHOD]     an encrypted archive with the one file INPUT
 *   tool list ARCHIVE key KEYFILE | test ... | info ... | x ARCHIVE OUTDIR key KEYFILE
 *   tool [script]                                      read the lines of BPR_CMDS.TXT as commands, write the results to BPR_OUT.TXT
 *                                                      (for the emulators, which have no command line); a line "entropy FILE" names
 *                                                      the entropy file
 */
#include <stdlib.h>
#include <ctype.h>
#include <sys/stat.h>
#include "../src/core/compress.h"
#include "../src/frontend/common/gui_enc_retro.h"

static FILE *g_out;
static char g_entropy_file[512];

#ifdef BPR_TOOL_VOLUMES
/* Host only: volume sets through the shared volume code (the GUIs use it with their own hooks) */
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#define BP_VOL_NO_NOTE 1
#define BP_VOL_VERBOSE_EXPR 0
#endif

static long f_read(void *h, void *b, bp_uint32 n) { return (long)fread(b, 1, n, (FILE *)h); }
static long f_write(void *h, const void *b, bp_uint32 n) { return (long)fwrite(b, 1, n, (FILE *)h); }
static int f_seek(void *h, bp_off_t o, int w) { return fseek((FILE *)h, (long)o, w); }
static bp_off_t f_tell(void *h) { return (bp_off_t)ftell((FILE *)h); }
static bp_io_t make_io(FILE *fp)
{
    bp_io_t io;
    io.read = f_read; io.write = f_write; io.seek = f_seek; io.tell = f_tell; io.handle = fp;
    return io;
}
#ifdef BPR_TOOL_VOLUMES
static void bp_io_from_file(bp_io_t *io, FILE *fp) { *io = make_io(fp); }
#include "../src/frontend/posix/volume_files.h"
#endif

/* one volume: the source hands out the one stream */
static bp_io_t *src_open(void *u, bp_uint16 n, int reason) { (void)n; return reason == BP_OK ? (bp_io_t *)u : NULL; }
static void src_close(void *u, bp_io_t *io) { (void)u; (void)io; }
static void make_src(bp_volume_source_t *s, bp_io_t *io) { s->open = src_open; s->close = src_close; s->user = io; }

static double u64d(bp_uint64 v) { return (double)v.lo + (double)v.hi * 4294967296.0; }

static int list_cb(const bp_entry_t *e, void *ud)
{
    (void)ud;
    if (e->entry_type == BP_TYPE_META || e->entry_type == BP_TYPE_RSRC) return 0;
    fprintf(g_out, "entry %s %.0f\n", e->name, u64d(e->original_size));
    return 0;
}

static void test_cb(const bp_entry_t *e, int result, void *ud)
{
    (void)e;
    if (result != BP_OK) *(int *)ud = result;
}

static char g_outdir[256];

static bp_io_t *x_open(const bp_entry_t *e, void *ud)
{
    static bp_io_t io;
    char path[600];
    FILE *f;
    (void)ud;
    if (e->entry_type != BP_TYPE_DATA) return NULL;
    sprintf(path, "%s/%s", g_outdir, e->name);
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

static int read_key(const char *kind, const char *file)
{
    return strcmp(kind, "key") == 0 && bpr_load_key_file(file) == 0;
}

static int read_write_key(const char *kind, const char *file)
{
    return strcmp(kind, "key") == 0 && bpr_load_write_key(file) == 0;
}

/* run one command given as words; returns the exit status of the command */
static int run_cmd(int argc, char **argv)
{
    int rc = 2;
    if (argc >= 2 && strcmp(argv[1], "entropy") == 0 && argc >= 3) {
        sprintf(g_entropy_file, "%.500s", argv[2]);
        fprintf(g_out, "entropy file named\n");
        return 0;
    }
#ifdef BPR_TOOL_VOLUMES
    if (argc >= 7 && strcmp(argv[1], "vcreate") == 0) {          /* vcreate ARCHIVE INPUT key KEYFILE VOLBYTES */
        FILE *in = fopen(argv[3], "rb");
        bp_io_t iio;
        bp_archive_t ar;
        bp_vol_files_t vf;
        bp_volume_sink_t sink;
        long size = 0;
        const char *ef = g_entropy_file[0] ? g_entropy_file : getenv("BPR_ENTROPY_FILE");
        if (!in || !read_write_key(argv[4], argv[5]) || vol_files_init(&vf, argv[2]) != 0 || ef == NULL ||
            bpr_import_entropy_file(ef, 7UL, 8UL) != 0) { fprintf(g_out, "result: setup failed\n"); return 3; }
        fseek(in, 0L, SEEK_END); size = ftell(in); fseek(in, 0L, SEEK_SET);
        iio = make_io(in);
        memset(&ar, 0, sizeof ar);
        vol_sink_init(&vf, &sink);
        rc = bpr_open_writer(NULL, &sink, bp_u64_from_u32((bp_uint32)atol(argv[6])), BP_METHOD_BOLTLZ, 2);
        if (rc == BP_OK)
            rc = bp_archive_add_entry_ex(&ar, "V.BIN", BP_TYPE_DATA, BP_OS_UNKNOWN, &iio, bp_u64_from_u32((bp_uint32)size), bp_u64_from_u32(0UL), 0);
        if (rc == BP_OK) rc = bpr_finalize(&ar);
        bpr_writer_abandon();
        if (rc != BP_OK) vol_remove_written(&vf);
        fprintf(g_out, "volumes written: %u\n", vf.written);
        fclose(in);
        fprintf(g_out, "result: %d\n", rc);
        return rc == BP_OK ? 0 : 1;
    }
#endif
    if (argc >= 6 && strcmp(argv[1], "create") == 0) {
        FILE *in = fopen(argv[3], "rb"), *out = fopen(argv[2], "w+b");
        bp_io_t iio, oio;
        bp_archive_t ar;
        long size = 0;
        const char *base = argv[3], *p;
        int method = argc > 6 ? atoi(argv[6]) : BP_METHOD_BOLTLZ;
        if (!in || !out || !read_write_key(argv[4], argv[5])) { fprintf(g_out, "result: setup failed\n"); return 3; }
        for (p = argv[3]; *p; p++) if (*p == '/' || *p == ':' || *p == '\\') base = p + 1;
        fseek(in, 0L, SEEK_END);
        size = ftell(in);
        fseek(in, 0L, SEEK_SET);
        iio = make_io(in);
        oio = make_io(out);
        memset(&ar, 0, sizeof ar);
        rc = bpr_open_writer(&oio, NULL, bp_u64_from_u32(0UL), method, method == BP_METHOD_BOLTLZ ? 2 : (method == BP_METHOD_FLUFF ? 6 : 0));
        if (rc == BP_ERR_ENTROPY) {                 /* what the GUIs do: ask for a file of random bytes, then try again */
            const char *ef = g_entropy_file[0] ? g_entropy_file : getenv("BPR_ENTROPY_FILE");
            fprintf(g_out, "no entropy: asking for a file\n");
            if (ef != NULL && bpr_import_entropy_file(ef, 12345UL, 678UL) == 0) rc = bpr_open_writer(&oio, NULL, bp_u64_from_u32(0UL), method, 0);
        }
        if (rc == BP_OK)
            rc = bp_archive_add_entry_ex(&ar, base, BP_TYPE_DATA, BP_OS_UNKNOWN, &iio, bp_u64_from_u32((bp_uint32)size),
                                         bp_u64_from_u32(0UL), 0);
        if (rc == BP_OK) rc = bpr_finalize(&ar);
        bpr_writer_abandon();
        if (fclose(out) != 0 && rc == BP_OK) rc = BP_ERR_IO;
        fclose(in);
    } else if (argc >= 5 && (strcmp(argv[1], "list") == 0 || strcmp(argv[1], "test") == 0 || strcmp(argv[1], "info") == 0 ||
                             (argc >= 6 && strcmp(argv[1], "x") == 0)
#ifdef BPR_TOOL_VOLUMES
                             || strcmp(argv[1], "vlist") == 0 || strcmp(argv[1], "vtest") == 0 ||
                             (argc >= 6 && strcmp(argv[1], "vx") == 0)
#endif
                             )) {
        /* as the GUIs do: first without a key; an encrypted archive says so (BP_ERR_PASSWORD), then the key file is asked for */
        int use_vol = argv[1][0] == 'v' && argv[1][1] != '\0' && strcmp(argv[1], "vlist") * strcmp(argv[1], "vtest") * strcmp(argv[1], "vx") == 0;
        const char *op = argv[1] + (use_vol ? 1 : 0);
        int extract = strcmp(op, "x") == 0;
        const char *kind = argv[extract ? 4 : 3], *kfile = argv[extract ? 5 : 4];
        int attempt;
        bpr_key_wipe();
        for (attempt = 0; attempt < 2; attempt++) {
            FILE *fp = use_vol ? NULL : fopen(argv[2], "rb");
            bp_io_t io;
            bp_volume_source_t src;
#ifdef BPR_TOOL_VOLUMES
            bp_vol_files_t vf;
#endif
            if (!use_vol && !fp) { fprintf(g_out, "result: setup failed\n"); return 3; }
            if (attempt == 1 && !read_key(kind, kfile)) { if (fp) fclose(fp); fprintf(g_out, "result: setup failed\n"); return 3; }
#ifdef BPR_TOOL_VOLUMES
            if (use_vol) {
                if (vol_files_init(&vf, argv[2]) != 0) return 3;
                vf.interactive = 0;
                src.open = vol_src_open; src.close = vol_src_close; src.user = &vf;
            } else
#endif
            {
                io = make_io(fp);
                make_src(&src, &io);
            }
            if (strcmp(op, "list") == 0) rc = bpr_list_volumes(&src, list_cb, NULL);
            else if (strcmp(op, "test") == 0) {
                int bad = BP_OK;
                rc = bpr_test_volumes(&src, test_cb, &bad, NULL, NULL);
                if (rc == BP_OK) rc = bad;
            } else if (strcmp(op, "info") == 0) {
                bp_archive_info_t info;
                bp_uint32 sidecars = 0;
                memset(&info, 0, sizeof info);
                rc = bpr_info_volumes(&src, &info, &sidecars);
                if (rc == BP_OK)
                    fprintf(g_out, "version=%u entries=%lu dirs=%lu sidecars=%lu orig=%.0f comp=%.0f\n", (unsigned)info.version,
                            (unsigned long)info.entry_count, (unsigned long)info.dir_count, (unsigned long)sidecars,
                            u64d(info.total_original), u64d(info.total_compressed));
            } else {
                sprintf(g_outdir, "%.200s", argv[3]);
                rc = bpr_extract_volumes(&src, x_open, x_done, NULL, NULL);
            }
#ifdef BPR_TOOL_VOLUMES
            if (use_vol) vol_source_done(&vf);
#endif
            if (fp) fclose(fp);
            if (rc != BP_ERR_PASSWORD) break;
        }
    }
    fprintf(g_out, "result: %d\n", rc);
    bpr_key_wipe();
    return rc == BP_OK ? 0 : 1;
}

/* A Create does not touch the key of the archive that is open: key A reads archive A, key B (the writer's own slot) makes a new
 * archive, and A still opens without being loaded again; the writer's key is gone after finalize. */
static int secrets_selftest(const char *archive_a, const char *key_a, const char *key_b, const char *input)
{
    int fails = 0, rc;
    FILE *fp;
    bp_io_t io;
    bp_volume_sink_t *no_sink = NULL;
    bp_archive_t ar;
    FILE *in, *out;
    bp_io_t iio, oio;
    long size;
    bp_volume_source_t src;

    if (bpr_load_key_file(key_a) != 0 || bpr_load_write_key(key_b) != 0) return 3;
    fp = fopen(archive_a, "rb");
    if (!fp) return 3;
    io = make_io(fp);
    make_src(&src, &io);
    rc = bpr_list_volumes(&src, list_cb, NULL);
    if (rc != BP_OK) { fprintf(g_out, "FAIL A does not open before (%d)\n", rc); fails++; }
    in = fopen(input, "rb");
    out = fopen("secrets-made.blt", "w+b");
    if (!in || !out) return 3;
    fseek(in, 0L, SEEK_END); size = ftell(in); fseek(in, 0L, SEEK_SET);
    iio = make_io(in);
    oio = make_io(out);
    memset(&ar, 0, sizeof ar);
    (void)no_sink;
    if (bpr_import_entropy_file(getenv("BPR_ENTROPY_FILE") ? getenv("BPR_ENTROPY_FILE") : "", 1UL, 2UL) != 0) { fprintf(g_out, "FAIL no entropy file\n"); return 3; }
    rc = bpr_open_writer(&oio, NULL, bp_u64_from_u32(0UL), BP_METHOD_BOLTLZ, 2);
    if (rc == BP_OK) rc = bp_archive_add_entry_ex(&ar, "S.BIN", BP_TYPE_DATA, BP_OS_UNKNOWN, &iio, bp_u64_from_u32((bp_uint32)size), bp_u64_from_u32(0UL), 0);
    if (rc == BP_OK) rc = bpr_finalize(&ar);
    bpr_writer_abandon();
    fclose(out);
    fclose(in);
    if (rc != BP_OK) { fprintf(g_out, "FAIL making the archive (%d)\n", rc); fails++; }
    if (g_bpr_wkey.have) { fprintf(g_out, "FAIL the writer's key was not wiped\n"); fails++; }
    rc = bpr_list_volumes(&src, list_cb, NULL);              /* A's key was never reloaded */
    if (rc != BP_OK) { fprintf(g_out, "FAIL the open archive lost its key (%d)\n", rc); fails++; }
    fclose(fp);
    fprintf(g_out, "secrets: %d failed\n", fails);
    return fails ? 1 : 0;
}

int main(int argc, char **argv)
{
    bp_compress_init();
    g_out = stdout;
    if (argc == 6 && strcmp(argv[1], "secrets") == 0) return secrets_selftest(argv[2], argv[3], argv[4], argv[5]);
    if (argc == 1 || (argc == 2 && strcmp(argv[1], "script") == 0)) {      /* the emulators start the program without arguments */
        FILE *cmds = fopen("BPR_CMDS.TXT", "r");
        char line[1024], *words[16];
        int status = 0;
        g_out = fopen("BPR_OUT.TXT", "w");
        if (!cmds || !g_out) return 9;
        while (fgets(line, sizeof line, cmds)) {
            int n = 0;
            char *p = line;
            words[n++] = (char *)"tool";
            while (*p && n < 15) {
                while (*p == ' ' || *p == '\t') p++;
                if (*p == '\0' || *p == '\n' || *p == '\r') break;
                words[n++] = p;
                while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
                if (*p) *p++ = '\0';
            }
            if (n > 1) {
                fprintf(g_out, "> %s %s\n", words[1], n > 2 ? words[2] : "");
                if (run_cmd(n, words) != 0) status = 1;
                fflush(g_out);
            }
        }
        fprintf(g_out, "script done %d\n", status);
        fclose(g_out);
        fclose(cmds);
        return status;
    }
    {
        int rc = run_cmd(argc, argv);
        return rc;
    }
}
