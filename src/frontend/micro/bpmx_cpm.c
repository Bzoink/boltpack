/*
 * bpmx_cpm.c -- the BoltPack Micro extractor's port for CP/M-80 (EXPERIMENTAL), for SDCC.
 *
 *   BPMX [-L] [-T] [-F] ARCHIVE.BLM
 *
 * A CP/M name is NAME.EXT in upper case: at most 8 and 3 characters, letters, digits and
 * ! # $ % & ' ( ) - @ ^ _ { } ~. Any other archive name is skipped and reported. A CP/M file
 * is a whole number of 128-byte records, so an extracted file whose length is not a multiple
 * of 128 is padded with ^Z.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include "micro.h"
#include "micro_cpm.h"
#include "bpmx_port.h"

extern int bpmx_main(int argc, char **argv);

int cpm_cli_main(int argc, char **argv)
{
    return bpmx_main(argc, argv);
}

static cpm_fcb_t arc_fcb, out_fcb;
static unsigned char rsect[128], wsect[128];
static unsigned arc_pos, out_n;
static unsigned char arc_eof;

void bpmx_puts(const char *s) { cpm_puts(s); }
int bpmx_getline(char *buf, unsigned max) { return cpm_getline(buf, max); }

int bpmx_arc_open(const char *name)
{
    if (cpm_make_fcb(name, &arc_fcb) != 0) return 1;
    if (cpm_bdos(CPM_OPEN, (unsigned)&arc_fcb) == 0xFF) return 1;
    arc_pos = 128U;
    arc_eof = 0;
    return 0;
}

void bpmx_arc_close(void)
{
    cpm_bdos(CPM_CLOSE, (unsigned)&arc_fcb);
}

unsigned bpmx_arc_read(unsigned char *buf, unsigned n)
{
    unsigned got = 0U;

    while (n != 0U) {
        if (arc_pos == 128U) {
            if (arc_eof) break;
            cpm_bdos(CPM_SETDMA, (unsigned)rsect);
            if (cpm_bdos(CPM_READ, (unsigned)&arc_fcb) != 0) { arc_eof = 1; break; }
            arc_pos = 0U;
        }
        *buf++ = rsect[arc_pos++];
        got++;
        n--;
    }
    return got;
}

static int name_char_ok(unsigned char c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) return 1;
    switch (c) {
    case '!': case '#': case '$': case '%': case '&': case '\'': case '(': case ')': case '-':
    case '@': case '^': case '_': case '{': case '}': case '~': return 1;
    default: return 0;
    }
}

int bpmx_native_name(const unsigned char *name, unsigned len, char *out, unsigned max)
{
    unsigned i, n = 0U, dot = len;

    if (len == 0U || len + 1U > max) return 1;
    for (i = 0U; i < len; i++) {
        if (name[i] == '.') {
            if (dot != len) return 1;                 /* more than one dot */
            dot = i;
        } else if (!name_char_ok(name[i])) {
            return 1;
        }
    }
    if (dot == 0U || dot > 8U) return 1;              /* the name part is 1 to 8 characters */
    if (dot != len && (len - dot - 1U > 3U)) return 1;   /* the extension is at most 3 */
    if (dot == len && len > 8U) return 1;
    for (i = 0U; i < len; i++) {
        unsigned char c = name[i];
        if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 32);
        out[n++] = (char)c;
    }
    out[n] = '\0';
    return 0;
}

int bpmx_dir_create(const char *native)
{
    (void)native;
    return 1;                       /* CP/M-80 has a flat 8.3 file namespace */
}

int bpmx_file_exists(const char *native)
{
    cpm_fcb_t f;
    if (cpm_make_fcb(native, &f) != 0) return 0;
    return cpm_bdos(CPM_OPEN, (unsigned)&f) != 0xFF;
}

int bpmx_file_create(const char *native)
{
    if (cpm_make_fcb(native, &out_fcb) != 0) return 1;
    cpm_bdos(CPM_DELETE, (unsigned)&out_fcb);
    if (cpm_bdos(CPM_MAKE, (unsigned)&out_fcb) == 0xFF) return 1;
    out_n = 0U;
    return 0;
}

static int flush_record(void)
{
    cpm_bdos(CPM_SETDMA, (unsigned)wsect);
    out_n = 0U;
    return cpm_bdos(CPM_WRITE, (unsigned)&out_fcb) != 0;
}

int bpmx_file_write(const unsigned char *buf, unsigned n)
{
    while (n != 0U) {
        wsect[out_n++] = *buf++;
        n--;
        if (out_n == 128U && flush_record()) return 1;
    }
    return 0;
}

int bpmx_file_close(void)
{
    int bad = 0;
    if (out_n > 0U) {
        while (out_n < 128U) wsect[out_n++] = 0x1A;
        bad = flush_record();
    }
    if (cpm_bdos(CPM_CLOSE, (unsigned)&out_fcb) == 0xFF) bad = 1;
    return bad;
}

void bpmx_file_remove(const char *native)
{
    cpm_fcb_t f;
    if (cpm_make_fcb(native, &f) == 0) cpm_bdos(CPM_DELETE, (unsigned)&f);
}
