/*
 * bpmk_port.h -- what the BoltPack Micro creator needs from the system (EXPERIMENTAL).
 * bpmk.c is the portable program; each system supplies these functions (bpmk_stdio.c
 * for hosts and cc65 targets, bpmk_cpm.c for CP/M-80). The Micro writer also needs
 * mu_dst_write and mu_src_read (micro.h), which the port implements on top of these.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#ifndef BPMK_PORT_H
#define BPMK_PORT_H

/* Console. */
void bpmk_puts(const char *s);
/* Read a line (without the newline) into buf; returns 0 at the end of input. */
int bpmk_getline(char *buf, unsigned max);

/* The archive being written. */
int bpmk_out_open(const char *name);          /* 0 on success */
int bpmk_out_close(void);                     /* 0 on success */
void bpmk_out_remove(const char *name);       /* delete a partly written archive */

/* A source file. */
int bpmk_in_open(const char *name);           /* 0 on success */
void bpmk_in_close(void);

/* The archive name of a file: the characters a Micro name may hold (UTF-8; ASCII
 * here), without any directory. Writes at most 63 bytes into out and returns the
 * length, 0 if there is none. native is the name as the user typed it. */
unsigned bpmk_archive_name(const char *native, unsigned char *out);

#endif
