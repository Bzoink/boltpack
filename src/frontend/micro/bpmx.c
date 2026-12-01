/*
 * bpmx.c -- BoltPack Micro extractor (EXPERIMENTAL). Portable C89 for small machines; the
 * system-specific part is in bpmx_port.h. See docs/micro-format-1.2.md.
 *
 *   bpmx [-l] [-t] [-f] ARCHIVE
 *
 * Extracts the files and directories of a Micro archive. -l lists, -t tests
 * (decodes everything and checks the CRC-16 of each file, writes nothing), -f replaces
 * files that already exist (otherwise they are skipped and reported). A file that fails
 * its CRC-16 is deleted, as the specification asks. A name this system cannot hold is
 * skipped and reported, never shortened. With no arguments it asks for the archive name.
 * Exit status 0 means everything was done; 1 means something was skipped or failed.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include "micro.h"
#include "bpmx_port.h"

static mu_u8 inbuf[MU_BUF_SIZE];
static mu_u8 outbuf[MU_BUF_SIZE];

static int mode;                        /* 0 extract, 'l' list, 't' test (no initialiser: SDCC would put it
                                           after the data, and a CP/M program has no start-up code to copy it) */
static int force;
static int writing;                     /* an output file is open */
static char cur[BPMX_NATIVE_MAX];       /* the native name of the file being written */
static mu_u8 curname[MU_NAME_MAX];
static unsigned curlen;
static unsigned n_ok, n_skip, n_err;

static void putnum(mu_u32 n)
{
    static const mu_u32 tens[] = { 1000000000UL, 100000000UL, 10000000UL, 1000000UL, 100000UL, 10000UL,
                                   1000UL, 100UL, 10UL };
    char c[2];
    unsigned k;
    int started = 0;

    c[1] = '\0';
    for (k = 0U; k < 9U; k++) {
        unsigned d = 0U;
        while (n >= tens[k]) { n -= tens[k]; d++; }
        if (d != 0U || started) { c[0] = (char)('0' + (int)d); bpmx_puts(c); started = 1; }
    }
    c[0] = (char)('0' + (int)(unsigned)n);
    bpmx_puts(c);
}

/* The archive name, ASCII as is and anything else as '?' (a console may not show it). */
static void put_archive_name(const mu_u8 *name, unsigned len)
{
    char c[2];
    unsigned i;
    c[1] = '\0';
    for (i = 0U; i < len; i++) {
        c[0] = name[i] < 0x80U ? (char)name[i] : '?';
        bpmx_puts(c);
    }
}

unsigned mu_in_read(mu_u8 *buf, unsigned n)
{
    return bpmx_arc_read(buf, n);
}

int mu_out_begin(const mu_u8 *name, unsigned len, mu_u32 size, int method, int type)
{
    unsigned i;

    for (i = 0U; i < len; i++) curname[i] = name[i];
    curlen = len;
    writing = 0;
    if (mode == 'l') {
        put_archive_name(name, len);
        bpmx_puts("  ");
        if (type == MU_ENTRY_DIR) bpmx_puts("directory\n");
        else {
            putnum(size);
            bpmx_puts(method == MU_METHOD_STORED ? "  stored\n" : method == MU_METHOD_LITE ? "  BoltLite\n" : "  unknown method\n");
        }
        return MU_OUT_SKIP;
    }
    if (mode == 't') return MU_OUT_EXTRACT;           /* decode and check, write nothing */
    if (bpmx_native_name(name, len, cur, BPMX_NATIVE_MAX) != 0) {
        bpmx_puts("skipped, this system cannot hold the name: ");
        put_archive_name(name, len);
        bpmx_puts("\n");
        n_skip++;
        return MU_OUT_SKIP;
    }
    if (type == MU_ENTRY_DIR) {
        if (bpmx_dir_create(cur) != 0) {
            bpmx_puts("cannot create directory: ");
            bpmx_puts(cur);
            bpmx_puts("\n");
            n_err++;
            return MU_OUT_SKIP;
        }
        return MU_OUT_EXTRACT;
    }
    if (!force && bpmx_file_exists(cur)) {
        bpmx_puts("skipped, the file exists (use -f): ");
        bpmx_puts(cur);
        bpmx_puts("\n");
        n_skip++;
        return MU_OUT_SKIP;
    }
    if (bpmx_file_create(cur) != 0) {
        bpmx_puts("cannot create: ");
        bpmx_puts(cur);
        bpmx_puts("\n");
        n_err++;
        return MU_OUT_SKIP;
    }
    writing = 1;
    return MU_OUT_EXTRACT;
}

int mu_out_write(const mu_u8 *buf, unsigned n)
{
    if (mode == 't') return 0;
    return bpmx_file_write(buf, n);
}

void mu_out_end(int status)
{
    int bad = status != MU_OK;

    if (writing) {
        if (bpmx_file_close() != 0) {
            bad = 1;
            if (status == MU_OK) status = MU_ERR_IO;
        }
        if (bad) bpmx_file_remove(cur);
        writing = 0;
    }
    put_archive_name(curname, curlen);
    if (!bad) {
        bpmx_puts(mode == 't' ? " ok\n" : "\n");
        n_ok++;
        return;
    }
    n_err++;
    bpmx_puts(": ");
    bpmx_puts(status == MU_ERR_CHECKSUM ? "CRC error, the file was removed" :
              status == MU_ERR_UNSUPPORTED ? "unsupported method" :
              status == MU_ERR_CORRUPT ? "damaged data, the file was removed" :
              status == MU_ERR_IO ? "could not be written (disk full?), the file was removed" :
              "failed");
    bpmx_puts("\n");
}

static const char *describe(int rc)
{
    switch (rc) {
    case MU_ERR_NOT_ARCHIVE: return "this is not a BoltPack archive";
    case MU_ERR_VERSION: return "not a Micro archive of a version this program reads";
    case MU_ERR_UNSUPPORTED: return "the archive uses a feature this program does not have";
    case MU_ERR_CORRUPT: return "the archive is damaged";
    case MU_ERR_CHECKSUM: return "a file failed its CRC-16";
    case MU_ERR_TRUNCATED: return "the archive ends too soon";
    case MU_ERR_BLOCK_SIZE: return "the archive's blocks are larger than this program's buffers";
    case MU_ERR_IO: return "a read or write failed";
    default: return "the archive could not be read";
    }
}

int bpmx_main(int argc, char **argv)
{
    char arc[BPMX_NATIVE_MAX];
    int i, have = 0, rc;
    unsigned k;

    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] != '\0' && argv[i][2] == '\0') {
            if (argv[i][1] == 'l') mode = 'l';
            else if (argv[i][1] == 't') mode = 't';
            else if (argv[i][1] == 'f') force = 1;
            else { bpmx_puts("bpmx: unknown option\n"); return 2; }
        } else if (!have) {
            for (k = 0U; k < BPMX_NATIVE_MAX - 1U && argv[i][k] != '\0'; k++) arc[k] = argv[i][k];
            arc[k] = '\0';
            have = 1;
        } else {
            bpmx_puts("bpmx: one archive at a time\n");
            return 2;
        }
    }
    if (!have) {
        bpmx_puts("Archive: ");
        if (!bpmx_getline(arc, BPMX_NATIVE_MAX) || arc[0] == '\0') return 2;
    }
    if (bpmx_arc_open(arc) != 0) {
        bpmx_puts("bpmx: cannot open ");
        bpmx_puts(arc);
        bpmx_puts("\n");
        return 1;
    }
    rc = mu_extract(inbuf, outbuf);
    bpmx_arc_close();
    if (rc != MU_OK && rc != MU_ERR_CHECKSUM && rc != MU_ERR_UNSUPPORTED) {
        bpmx_puts("bpmx: ");
        bpmx_puts(describe(rc));
        bpmx_puts("\n");
    }
    if (mode != 'l') {
        putnum(n_ok);
        bpmx_puts(mode == 't' ? " files tested, " : " files extracted, ");
        putnum(n_skip);
        bpmx_puts(" skipped, ");
        putnum(n_err);
        bpmx_puts(" with errors\n");
    }
    return (rc != MU_OK || n_skip != 0U || n_err != 0U) ? 1 : 0;
}
