/*
 * bpmk_stdio.c -- the BoltPack Micro creator's port for hosts and cc65 targets, on stdio
 * (EXPERIMENTAL). Also the port the tests run on Linux and in sim65.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include <stdio.h>
#include <string.h>
#include "micro.h"
#include "bpmk_port.h"

extern int bpmk_main(int argc, char **argv);

static FILE *out_f, *in_f;

void bpmk_puts(const char *s) { fputs(s, stdout); }

int bpmk_getline(char *buf, unsigned max)
{
    unsigned n;
    if (fgets(buf, (int)max, stdin) == NULL) return 0;
    n = (unsigned)strlen(buf);
    while (n > 0U && (buf[n - 1U] == '\n' || buf[n - 1U] == '\r')) buf[--n] = '\0';
    return 1;
}

int bpmk_out_open(const char *name) { out_f = fopen(name, "wb"); return out_f == NULL; }
int bpmk_out_close(void) { int r = out_f != NULL && fclose(out_f) != 0; out_f = NULL; return r; }
#if defined(__SIM6502__) || defined(__SIM65C02__)
/* the sim65 library has no remove(): leave an empty file instead of a partial archive */
void bpmk_out_remove(const char *name) { FILE *f = fopen(name, "wb"); if (f != NULL) fclose(f); }
#else
void bpmk_out_remove(const char *name) { remove(name); }
#endif
int bpmk_in_open(const char *name) { in_f = fopen(name, "rb"); return in_f == NULL; }
void bpmk_in_close(void) { if (in_f != NULL) fclose(in_f); in_f = NULL; }

int mu_dst_write(const mu_u8 *buf, unsigned n)
{
    return out_f != NULL && fwrite(buf, 1U, n, out_f) == n ? 0 : 1;
}

unsigned mu_src_read(mu_u8 *buf, unsigned n)
{
    return in_f != NULL ? (unsigned)fread(buf, 1U, n, in_f) : 0U;
}

/* The base name, 63 bytes at most. On a Commodore machine the letters typed in the
 * default character set are PETSCII; they are mapped to ASCII. */
unsigned bpmk_archive_name(const char *native, unsigned char *out)
{
    const char *p = native;
    unsigned n = 0U;
#if defined(__CBM__) && !defined(__APPLE2__)
    const char *q;
    for (q = native; *q != '\0'; q++)
        if (*q == '/' || *q == '\\' || *q == ':') p = q + 1;
#else
    if (native[0] == ':') p = native + 1;
    else {
        const char *colon = strchr(native, ':');
        if (colon != NULL) p = colon + 1;              /* drop a ProDOS volume prefix */
        else if (native[0] == '/' || native[0] == '\\') {
#if defined(__APPLE2__)
            p = native + 1;                            /* ProDOS root-relative path */
#else
            const char *q;
            for (q = native; *q != '\0'; q++)
                if (*q == '/' || *q == '\\') p = q + 1; /* host absolute input: keep its leaf */
#endif
        }
    }
#endif
    while (*p != '\0' && n < MU_NAME_MAX) {
        unsigned char c = (unsigned char)*p++;
#if !defined(__CBM__) || defined(__APPLE2__)
        if (c == ':' || c == '\\') c = '/';
        if (c == '/' && (n == 0U || out[n - 1U] == '/')) continue;
#endif
#ifdef __CBM__
        if (c >= 0xC1U && c <= 0xDAU) c = (unsigned char)(c - 0xC1U + 0x41U);
        else if (c >= 0x41U && c <= 0x5AU) c = (unsigned char)(c - 0x41U + 0x61U);
#endif
        out[n++] = c;
    }
    return *p == '\0' ? n : 0U;                       /* a name that is too long is refused */
}

int main(int argc, char **argv)
{
    return bpmk_main(argc, argv);
}
