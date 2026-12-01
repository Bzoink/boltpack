/*
 * bpmk.c -- BoltPack Micro creator (EXPERIMENTAL). Portable C89 for small machines;
 * the system-specific part is in bpmk_port.h. See docs/micro-format-1.2.md.
 *
 *   bpmk [-z] [-b CODE] ARCHIVE FILE...
 *
 * Makes a Micro archive of the files. Without -z the files are stored: nothing is
 * compressed, so it is fast on any machine. -z compresses with BoltLite (in a build
 * with MU_ENABLE_COMPRESS; the C encoder is slow on 8-bit machines). -b sets the block size,
 * 1 << CODE bytes, CODE 9 to MU_BUF_CODE (default MU_BUF_CODE). With no arguments it asks.
 *
 * The size of each file is found first (a file is read twice), because the format
 * writes the size before the data.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include "micro.h"
#include "bpmk_port.h"

#ifndef BPMK_MAXFILES
#define BPMK_MAXFILES 24
#endif
#define BPMK_NAMELEN 64

static mu_u8 inbuf[MU_BUF_SIZE];
#ifdef MU_ENABLE_COMPRESS
static mu_u8 outbuf[MU_BUF_SIZE];
#endif

static char native[BPMK_MAXFILES][BPMK_NAMELEN];     /* the file names as given */
static mu_u8 aname[BPMK_MAXFILES][MU_NAME_MAX];      /* their archive names */
static unsigned alen[BPMK_MAXFILES];
static mu_u32 asize[BPMK_MAXFILES];
static char archive[BPMK_NAMELEN];

static unsigned slen(const char *s)
{
    unsigned n = 0U;
    while (s[n] != '\0') n++;
    return n;
}

static int fold(int c)
{
    return (c >= 0x61 && c <= 0x7A) ? c - 32 : c;       /* ASCII letters, as numbers */
}

static int same_name(const mu_u8 *a, unsigned al, const mu_u8 *b, unsigned bl)
{
    unsigned i;
    if (al != bl) return 0;
    for (i = 0U; i < al; i++)
        if (fold(a[i]) != fold(b[i])) return 0;
    return 1;
}

static int path_parent(const mu_u8 *parent, unsigned pn, const mu_u8 *child, unsigned cn)
{
    return pn < cn && child[pn] == '/' && same_name(parent, pn, child, pn);
}

static int parent_seen(unsigned before, const mu_u8 *parent, unsigned pn)
{
    unsigned j;
    for (j = 0U; j < before; j++)
        if (alen[j] > pn && aname[j][pn] == '/' &&
            same_name(parent, pn, aname[j], pn)) return 1;
    return 0;
}

static int write_parent_dirs(unsigned file)
{
    unsigned i;
    for (i = 0U; i < alen[file]; i++) {
        if (aname[file][i] == '/' && !parent_seen(file, aname[file], i))
            if (mu_write_dir(aname[file], i) != MU_OK) return 1;
    }
    return 0;
}

/* A decimal number, by subtraction: no 32-bit divide, so no library code on small CPUs. */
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
        if (d != 0U || started) { c[0] = (char)('0' + (int)d); bpmk_puts(c); started = 1; }
    }
    c[0] = (char)('0' + (int)(unsigned)n);
    bpmk_puts(c);
}

static void fail(const char *what, const char *name)
{
    bpmk_puts("bpmk: ");
    bpmk_puts(what);
    if (name != 0) { bpmk_puts(": "); bpmk_puts(name); }
    bpmk_puts("\n");
}

/* Count the bytes of a file by reading it once. */
static int find_size(const char *name, mu_u32 *size)
{
    mu_u32 n = 0UL;
    unsigned got;

    if (bpmk_in_open(name) != 0) return 1;
    do {
        got = mu_src_read(inbuf, MU_BUF_SIZE);
        n += (mu_u32)got;
    } while (got == MU_BUF_SIZE);
    bpmk_in_close();
    *size = n;
    return 0;
}

static unsigned parse_code(const char *s)
{
    unsigned v = 0U;
    while (*s >= '0' && *s <= '9') { v = v * 10U + (unsigned)(*s - '0'); s++; }
    return v;
}

int bpmk_main(int argc, char **argv)
{
    int i, nfiles = 0, j, method = MU_METHOD_STORED, rc;
    unsigned code = MU_BUF_CODE;
    int have_archive = 0;
    mu_u8 *obuf;
    mu_u32 total = 0UL;

    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] == 'z' && argv[i][2] == '\0') {
#ifdef MU_ENABLE_COMPRESS
            method = MU_METHOD_LITE;
#else
            fail("compression is not in this build", 0);
            return 2;
#endif
        } else if (argv[i][0] == '-' && argv[i][1] == 'b' && argv[i][2] == '\0' && i + 1 < argc) {
            code = parse_code(argv[++i]);
        } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fail("unknown option", argv[i]);
            return 2;
        } else if (!have_archive) {
            if (slen(argv[i]) >= BPMK_NAMELEN) { fail("name too long", argv[i]); return 2; }
            { unsigned k = 0U; while ((archive[k] = argv[i][k]) != '\0') k++; }
            have_archive = 1;
        } else {
            if (nfiles >= BPMK_MAXFILES) { fail("too many files", 0); return 2; }
            if (slen(argv[i]) >= BPMK_NAMELEN) { fail("name too long", argv[i]); return 2; }
            { unsigned k = 0U; while ((native[nfiles][k] = argv[i][k]) != '\0') k++; }
            nfiles++;
        }
    }
    if (code < MU_MIN_CODE || code > MU_MAX_CODE || code > MU_BUF_CODE) {
        fail("block size code must be 9 to 13", 0);
        return 2;
    }
    if (!have_archive) {                              /* no arguments: ask */
        bpmk_puts("Archive: ");
        if (!bpmk_getline(archive, BPMK_NAMELEN) || archive[0] == '\0') return 2;
        for (;;) {
            if (nfiles >= BPMK_MAXFILES) break;
            bpmk_puts("File (empty line to finish): ");
            if (!bpmk_getline(native[nfiles], BPMK_NAMELEN) || native[nfiles][0] == '\0') break;
            nfiles++;
        }
    }
    if (nfiles == 0) { fail("no files", 0); return 2; }

    for (i = 0; i < nfiles; i++) {                    /* check everything before writing */
        alen[i] = bpmk_archive_name(native[i], aname[i]);
        if (alen[i] == 0U || !mu_path_ok(aname[i], alen[i])) {
            fail("cannot use this name in an archive", native[i]);
            return 1;
        }
        for (j = 0; j < i; j++)
            if (same_name(aname[i], alen[i], aname[j], alen[j]) ||
                path_parent(aname[i], alen[i], aname[j], alen[j]) ||
                path_parent(aname[j], alen[j], aname[i], alen[i])) {
                fail("two files have conflicting archive paths", native[i]);
                return 1;
            }
        if (find_size(native[i], &asize[i]) != 0) { fail("cannot read", native[i]); return 1; }
        total += asize[i];
    }

    if (bpmk_out_open(archive) != 0) { fail("cannot create", archive); return 1; }
    rc = mu_write_begin(code);
#ifdef MU_ENABLE_COMPRESS
    obuf = outbuf;
#else
    obuf = inbuf;                                     /* not used when nothing is compressed */
#endif
    for (i = 0; i < nfiles && rc == MU_OK; i++) {
        if (bpmk_in_open(native[i]) != 0) { fail("cannot read", native[i]); rc = MU_ERR_IO; break; }
        if (write_parent_dirs((unsigned)i) != 0) { fail("cannot write directory record", native[i]); rc = MU_ERR_IO; }
        if (rc != MU_OK) { bpmk_in_close(); break; }
        rc = mu_write_entry(aname[i], alen[i], asize[i], method, inbuf, obuf);
        bpmk_in_close();
        if (rc != MU_OK) {
            fail(rc == MU_ERR_IO ? "a file changed or could not be written" : "cannot add", native[i]);
        } else {
            bpmk_puts(native[i]);
            bpmk_puts(" ");
            putnum(asize[i]);
            bpmk_puts("\n");
        }
    }
    if (rc == MU_OK) rc = mu_write_end();
    if (bpmk_out_close() != 0 && rc == MU_OK) rc = MU_ERR_IO;
    if (rc != MU_OK) {
        bpmk_out_remove(archive);
        return 1;
    }
    putnum((mu_u32)nfiles);
    bpmk_puts(" files, ");
    putnum(total);
    bpmk_puts(" bytes\n");
    return 0;
}
