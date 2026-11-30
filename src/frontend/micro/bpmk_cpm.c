/*
 * bpmk_cpm.c -- the BoltPack Micro creator's port for CP/M-80 (EXPERIMENTAL), for SDCC:
 * BDOS file control blocks, records of 128 bytes, the command tail at 0080h.
 *
 *   BPMK [-Z] [-B n] ARCHIVE.BLM FILE...
 *
 * A CP/M file has no exact byte size: its length is a whole number of 128-byte records,
 * and that is what is archived (text files end in a ^Z byte and padding, which stay in
 * the archive). The archive is padded to whole records with ^Z after its end marker,
 * which a reader ignores.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include "micro.h"
#include "bpmk_port.h"

extern int bpmk_main(int argc, char **argv);
extern void bpmk_bdos(void);

unsigned char bd_fn, bd_a;
unsigned bd_de;

static unsigned char bdos(unsigned char fn, unsigned de)
{
    bd_fn = fn;
    bd_de = de;
    bpmk_bdos();
    return bd_a;
}

typedef struct {
    unsigned char dr, name[8], ext[3], ex, s1, s2, rc, d[16], cr, r[3];
} fcb_t;

static fcb_t in_fcb, out_fcb;
static unsigned char rsect[128], wsect[128];
static unsigned in_pos, out_n;
static unsigned char in_eof;

/* NAME.EXT, with an optional drive letter, into a file control block. 0 on success. */
static int make_fcb(const char *s, fcb_t *f)
{
    unsigned i, n;
    unsigned char *p = (unsigned char *)f;

    for (i = 0U; i < sizeof(fcb_t); i++) p[i] = 0;
    for (i = 0U; i < 8U; i++) f->name[i] = ' ';
    for (i = 0U; i < 3U; i++) f->ext[i] = ' ';
    if (s[0] != '\0' && s[1] == ':') {
        char d = s[0];
        if (d >= 'a' && d <= 'z') d = (char)(d - 32);
        if (d < 'A' || d > 'P') return 1;
        f->dr = (unsigned char)(d - 'A' + 1);
        s += 2;
    }
    n = 0U;
    while (*s != '\0' && *s != '.') {
        char c = *s++;
        if (c == '*' || c == '?' || c == ' ' || n >= 8U) return 1;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        f->name[n++] = (unsigned char)c;
    }
    if (n == 0U) return 1;
    if (*s == '.') {
        s++;
        n = 0U;
        while (*s != '\0') {
            char c = *s++;
            if (c == '*' || c == '?' || c == ' ' || c == '.' || n >= 3U) return 1;
            if (c >= 'a' && c <= 'z') c = (char)(c - 32);
            f->ext[n++] = (unsigned char)c;
        }
    }
    return 0;
}

void bpmk_puts(const char *s)
{
    while (*s != '\0') {
        if (*s == '\n') bdos(2, 13U);
        bdos(2, (unsigned char)*s);
        s++;
    }
}

int bpmk_getline(char *buf, unsigned max)
{
    static unsigned char line[66];
    unsigned i, n;

    line[0] = (unsigned char)(max > 64U ? 64U : max - 1U);
    bdos(10, (unsigned)line);
    bpmk_puts("\n");
    n = line[1];
    for (i = 0U; i < n; i++) buf[i] = (char)line[2U + i];
    buf[n] = '\0';
    return 1;
}

int bpmk_out_open(const char *name)
{
    if (make_fcb(name, &out_fcb) != 0) return 1;
    bdos(19, (unsigned)&out_fcb);                    /* delete an old one */
    if (bdos(22, (unsigned)&out_fcb) == 0xFF) return 1;
    out_n = 0U;
    return 0;
}

static int flush_record(void)
{
    bdos(26, (unsigned)wsect);
    out_n = 0U;
    return bdos(21, (unsigned)&out_fcb) != 0;
}

int bpmk_out_close(void)
{
    int bad = 0;
    if (out_n > 0U) {
        while (out_n < 128U) wsect[out_n++] = 0x1A;
        bad = flush_record();
    }
    if (bdos(16, (unsigned)&out_fcb) == 0xFF) bad = 1;
    return bad;
}

void bpmk_out_remove(const char *name)
{
    fcb_t f;
    if (make_fcb(name, &f) == 0) bdos(19, (unsigned)&f);
}

int bpmk_in_open(const char *name)
{
    if (make_fcb(name, &in_fcb) != 0) return 1;
    if (bdos(15, (unsigned)&in_fcb) == 0xFF) return 1;
    in_pos = 128U;
    in_eof = 0;
    return 0;
}

void bpmk_in_close(void)
{
    bdos(16, (unsigned)&in_fcb);
}

int mu_dst_write(const mu_u8 *buf, unsigned n)
{
    while (n != 0U) {
        wsect[out_n++] = *buf++;
        n--;
        if (out_n == 128U && flush_record()) return 1;
    }
    return 0;
}

unsigned mu_src_read(mu_u8 *buf, unsigned n)
{
    unsigned got = 0U;

    while (n != 0U) {
        if (in_pos == 128U) {
            if (in_eof) break;
            bdos(26, (unsigned)rsect);
            if (bdos(20, (unsigned)&in_fcb) != 0) { in_eof = 1; break; }
            in_pos = 0U;
        }
        *buf++ = rsect[in_pos++];
        got++;
        n--;
    }
    return got;
}

/* NAME.EXT: the drive letter is dropped, letters are upper case already. */
unsigned bpmk_archive_name(const char *native, unsigned char *out)
{
    unsigned n = 0U;
    if (native[0] != '\0' && native[1] == ':') native += 2;
    while (*native != '\0' && n < 12U) {
        char c = *native++;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        out[n++] = (unsigned char)c;
    }
    return *native == '\0' ? n : 0U;
}

static char tail[130];
static char *argvv[34];

/* Called from the startup code: split the command tail at 0080h into words. */
void bpmk_cpm_start(void)
{
    const unsigned char *t = (const unsigned char *)0x0080;
    unsigned n = t[0], i = 0U;
    int argc = 1;

    if (n > 127U) n = 127U;
    for (i = 0U; i < n; i++) tail[i] = (char)t[1U + i];
    tail[n] = '\0';
    argvv[0] = (char *)"BPMK";
    for (i = 0U; i < n && argc < 33; ) {
        while (i < n && tail[i] == ' ') tail[i++] = '\0';
        if (i < n) {
            argvv[argc++] = tail + i;
            while (i < n && tail[i] != ' ') i++;
        }
    }
    argvv[argc] = 0;
    for (i = 1U; (int)i < argc; i++)                 /* the options are upper case here */
        if (argvv[i][0] == '-' && argvv[i][1] >= 'A' && argvv[i][1] <= 'Z') argvv[i][1] = (char)(argvv[i][1] + 32);
    bpmk_main(argc, argvv);
}
