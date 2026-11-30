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
#include "micro_cpm.h"

extern int bpmk_main(int argc, char **argv);

int cpm_cli_main(int argc, char **argv)
{
    return bpmk_main(argc, argv);
}

static cpm_fcb_t in_fcb, out_fcb;
static unsigned char rsect[128], wsect[128];
static unsigned in_pos, out_n;
static unsigned char in_eof;

void bpmk_puts(const char *s) { cpm_puts(s); }
int bpmk_getline(char *buf, unsigned max) { return cpm_getline(buf, max); }

int bpmk_out_open(const char *name)
{
    if (cpm_make_fcb(name, &out_fcb) != 0) return 1;
    cpm_bdos(CPM_DELETE, (unsigned)&out_fcb);            /* delete an old one */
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

int bpmk_out_close(void)
{
    int bad = 0;
    if (out_n > 0U) {
        while (out_n < 128U) wsect[out_n++] = 0x1A;
        bad = flush_record();
    }
    if (cpm_bdos(CPM_CLOSE, (unsigned)&out_fcb) == 0xFF) bad = 1;
    return bad;
}

void bpmk_out_remove(const char *name)
{
    cpm_fcb_t f;
    if (cpm_make_fcb(name, &f) == 0) cpm_bdos(CPM_DELETE, (unsigned)&f);
}

int bpmk_in_open(const char *name)
{
    if (cpm_make_fcb(name, &in_fcb) != 0) return 1;
    if (cpm_bdos(CPM_OPEN, (unsigned)&in_fcb) == 0xFF) return 1;
    in_pos = 128U;
    in_eof = 0;
    return 0;
}

void bpmk_in_close(void)
{
    cpm_bdos(CPM_CLOSE, (unsigned)&in_fcb);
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
           cpm_bdos(CPM_SETDMA, (unsigned)rsect);
            if (cpm_bdos(CPM_READ, (unsigned)&in_fcb) != 0) { in_eof = 1; break; }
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
