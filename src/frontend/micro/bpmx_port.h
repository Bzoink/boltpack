/*
 * bpmx_port.h -- what the BoltPack Micro extractor needs from the system (EXPERIMENTAL).
 * bpmx.c is the portable program; each system supplies these functions (bpmx_stdio.c for
 * hosts and cc65 targets, bpmx_cpm.c for CP/M-80).
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#ifndef BPMX_PORT_H
#define BPMX_PORT_H

#define BPMX_NATIVE_MAX 80

void bpmx_puts(const char *s);
int bpmx_getline(char *buf, unsigned max);       /* 0 at the end of input */

/* The archive. */
int bpmx_arc_open(const char *name);             /* 0 on success */
void bpmx_arc_close(void);
unsigned bpmx_arc_read(unsigned char *buf, unsigned n);

/* Map an archive name (UTF-8) to a name this system can hold, as a C string in out.
 * Returns 0 on success, nonzero if it cannot be represented. The mapping must not
 * truncate or merge names (section 5.2 of the specification). */
int bpmx_native_name(const unsigned char *name, unsigned len, char *out, unsigned max);
int bpmx_dir_create(const char *native);          /* create or verify an extracted directory */

int bpmx_file_exists(const char *native);
int bpmx_file_create(const char *native);        /* replaces an existing file; 0 on success */
int bpmx_file_write(const unsigned char *buf, unsigned n);   /* 0 on success */
int bpmx_file_close(void);                       /* 0 on success */
void bpmx_file_remove(const char *native);

#endif
