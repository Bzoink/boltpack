/*
 * micro_cpm.c -- CP/M-80 support shared by the BoltPack Micro programs (EXPERIMENTAL).
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include "micro_cpm.h"

extern void cpm_bdos_call(void);

unsigned char cpm_fn, cpm_a;
unsigned cpm_de;

unsigned char cpm_bdos(unsigned char fn, unsigned de)
{
    cpm_fn = fn;
    cpm_de = de;
    cpm_bdos_call();
    return cpm_a;
}

int cpm_make_fcb(const char *s, cpm_fcb_t *f)
{
    unsigned i, n;
    unsigned char *p = (unsigned char *)f;

    for (i = 0U; i < sizeof(cpm_fcb_t); i++) p[i] = 0;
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

void cpm_puts(const char *s)
{
    while (*s != '\0') {
        if (*s == '\n') cpm_bdos(2, 13U);
        cpm_bdos(2, (unsigned char)*s);
        s++;
    }
}

int cpm_getline(char *buf, unsigned max)
{
    static unsigned char line[66];
    unsigned i, n;

    line[0] = (unsigned char)(max > 64U ? 64U : max - 1U);
    cpm_bdos(10, (unsigned)line);
    cpm_puts("\n");
    n = line[1];
    for (i = 0U; i < n; i++) buf[i] = (char)line[2U + i];
    buf[n] = '\0';
    return 1;
}

static char tail[130];
static char *argvv[34];

/* Called from the startup code: split the command tail at 0080h into words. */
void cpm_start(void)
{
    const unsigned char *t = (const unsigned char *)0x0080;
    unsigned n = t[0], i = 0U;
    int argc = 1;

    if (n > 127U) n = 127U;
    for (i = 0U; i < n; i++) tail[i] = (char)t[1U + i];
    tail[n] = '\0';
    argvv[0] = (char *)"MICRO";
    for (i = 0U; i < n && argc < 33; ) {
        while (i < n && tail[i] == ' ') tail[i++] = '\0';
        if (i < n) {
            argvv[argc++] = tail + i;
            while (i < n && tail[i] != ' ') i++;
        }
    }
    argvv[argc] = 0;
    for (i = 1U; (int)i < argc; i++)                 /* the options are lower case in the portable code */
        if (argvv[i][0] == '-' && argvv[i][1] >= 'A' && argvv[i][1] <= 'Z') argvv[i][1] = (char)(argvv[i][1] + 32);
    cpm_cli_main(argc, argvv);
}
