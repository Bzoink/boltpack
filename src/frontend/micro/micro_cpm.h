/*
 * micro_cpm.h -- CP/M-80 support shared by the BoltPack Micro programs (EXPERIMENTAL), for SDCC:
 * BDOS calls, file control blocks, the console and the command tail at 0080h.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#ifndef MICRO_CPM_H
#define MICRO_CPM_H

typedef struct {
    unsigned char dr, name[8], ext[3], ex, s1, s2, rc, d[16], cr, r[3];
} cpm_fcb_t;

#define CPM_OPEN    15
#define CPM_CLOSE   16
#define CPM_DELETE  19
#define CPM_READ    20
#define CPM_WRITE   21
#define CPM_MAKE    22
#define CPM_SETDMA  26

unsigned char cpm_bdos(unsigned char fn, unsigned de);

/* NAME.EXT, with an optional drive letter, into a file control block. 0 on success;
 * wildcards, spaces, a name over 8 or an extension over 3 characters are refused. */
int cpm_make_fcb(const char *s, cpm_fcb_t *f);

void cpm_puts(const char *s);
int cpm_getline(char *buf, unsigned max);

/* The program supplies this; cpm_start calls it with the words of the command tail. */
int cpm_cli_main(int argc, char **argv);

#endif
