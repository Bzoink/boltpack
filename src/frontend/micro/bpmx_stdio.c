/*
 * bpmx_stdio.c -- the BoltPack Micro extractor's port for hosts and cc65 targets, on stdio
 * (EXPERIMENTAL). Also the port the tests run on Linux and in sim65. Define
 * BPMX_UTF8_PASSTHROUGH on a host whose file system holds UTF-8 names.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include <stdio.h>
#include <string.h>
#if !defined(__CC65__) || defined(__APPLE2__)
#include <errno.h>
#if defined(__CC65__)
#include <unistd.h>
#else
#include <sys/stat.h>
#endif
#endif
#include "micro.h"
#include "bpmx_port.h"

extern int bpmx_main(int argc, char **argv);

static FILE *arc_f, *out_f;

void bpmx_puts(const char *s) { fputs(s, stdout); }

int bpmx_getline(char *buf, unsigned max)
{
    unsigned n;
    if (fgets(buf, (int)max, stdin) == NULL) return 0;
    n = (unsigned)strlen(buf);
    while (n > 0U && (buf[n - 1U] == '\n' || buf[n - 1U] == '\r')) buf[--n] = '\0';
    return 1;
}

int bpmx_arc_open(const char *name) { arc_f = fopen(name, "rb"); return arc_f == NULL; }
void bpmx_arc_close(void) { if (arc_f != NULL) fclose(arc_f); arc_f = NULL; }
unsigned bpmx_arc_read(unsigned char *buf, unsigned n)
{
    return arc_f != NULL ? (unsigned)fread(buf, 1U, n, arc_f) : 0U;
}

int bpmx_native_name(const unsigned char *name, unsigned len, char *out, unsigned max)
{
    unsigned i;
    if (len + 1U > max) return 1;
#ifdef __CBM__
    if (len > 16U) return 1;                          /* a Commodore file name has at most 16 characters */
#endif
    for (i = 0U; i < len; i++) {
        unsigned char c = name[i];
#ifndef BPMX_UTF8_PASSTHROUGH
        if (c >= 0x80U) return 1;
#endif
#ifdef __CBM__
        if (c >= 0x61U && c <= 0x7AU) c = (unsigned char)(c - 0x61U + 0x41U);   /* the inverse of the creator's mapping */
        else if (c >= 0x41U && c <= 0x5AU) c = (unsigned char)(c - 0x41U + 0xC1U);
#endif
        out[i] = (char)c;
    }
    out[len] = '\0';
    return 0;
}

int bpmx_dir_create(const char *native)
{
#if !defined(__CC65__) || defined(__APPLE2__)
    char path[BPMX_NATIVE_MAX];
    unsigned i, n = (unsigned)strlen(native);
    if (n == 0U || n >= sizeof path) return 1;
    memcpy(path, native, n + 1U);
    for (i = 1U; i <= n; i++) {
        if (path[i] == '/' || path[i] == '\0') {
            char save = path[i];
            path[i] = '\0';
            if (path[0] != '\0' && mkdir(path, 0777) != 0) {
#if !defined(__CC65__)
                struct stat st;
                if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
                    path[i] = save;
                    return 1;
                }
#else
                if (errno != EEXIST) {
                    path[i] = save;
                    return 1;
                }
#endif
            }
            path[i] = save;
        }
    }
    return 0;
#else
    (void)native;
    return 1;
#endif
}

int bpmx_file_exists(const char *native)
{
    FILE *f = fopen(native, "rb");
    if (f == NULL) return 0;
    fclose(f);
    return 1;
}

int bpmx_file_create(const char *native) { out_f = fopen(native, "wb"); return out_f == NULL; }
int bpmx_file_write(const unsigned char *buf, unsigned n)
{
    return out_f != NULL && fwrite(buf, 1U, n, out_f) == n ? 0 : 1;
}
int bpmx_file_close(void)
{
    int r = out_f != NULL && fclose(out_f) != 0;
    out_f = NULL;
    return r;
}

#if defined(__SIM6502__) || defined(__SIM65C02__)
/* the sim65 library has no remove(): leave an empty file instead of a damaged one */
void bpmx_file_remove(const char *native) { FILE *f = fopen(native, "wb"); if (f != NULL) fclose(f); }
#else
void bpmx_file_remove(const char *native) { remove(native); }
#endif

int main(int argc, char **argv)
{
    return bpmx_main(argc, argv);
}
