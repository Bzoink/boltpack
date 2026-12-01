/*
 * Shared format dispatch that preserves the open last-volume stream.
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#ifndef BP_ARCHIVE_PEEK_H
#define BP_ARCHIVE_PEEK_H
#include "bp_types.h"

/* The caller supplies the first six bytes of a potential archive. */
static int bp_header_format_version(const bp_uint8 *h)
{
    if (h[0] != BP_MAGIC_0 || h[1] != BP_MAGIC_1 ||
        h[2] != BP_MAGIC_2 || h[3] != BP_MAGIC_3)
        return 0;
    return (int)bp_read_le16(h + 4);
}

typedef struct {
    bp_volume_source_t real;
    bp_io_t           *held;      /* the last volume, opened to read its version */
    int                used;
} peek_t;

static bp_io_t *peek_open(void *user, bp_uint16 number, int reason)
{
    peek_t *p = (peek_t *)user;
    if (number == BP_VOLUME_LAST_REQUEST && reason == BP_OK && p->held != NULL && !p->used) {
        p->used = 1;
        if (p->held->seek != NULL && p->held->seek(p->held->handle, 0, 0) != 0) {
            /* cannot rewind: give it back and let the source open it again */
            if (p->real.close != NULL) p->real.close(p->real.user, p->held);
            p->held = NULL;
            return p->real.open(p->real.user, number, reason);
        }
        return p->held;
    }
    return p->real.open(p->real.user, number, reason);
}

static void peek_close(void *user, bp_io_t *io)
{
    peek_t *p = (peek_t *)user;
    if (io == p->held) p->held = NULL;
    if (p->real.close != NULL) p->real.close(p->real.user, io);
}

/* Open the last volume and read the format version from its header: 0 when it cannot be read as one. */
static int peek_version(peek_t *p)
{
    bp_uint8 h[6];
    bp_io_t *io;

    p->held = NULL;
    p->used = 0;
    io = p->real.open(p->real.user, BP_VOLUME_LAST_REQUEST, BP_OK);
    if (io == NULL) return -1;       /* the format 7 reader reports this as BP_ERR_VOLUME */
    p->held = io;
    if (io->seek == NULL || io->read == NULL || io->seek(io->handle, 0, 0) != 0 ||
        io->read(io->handle, h, 6) != 6)
        return 0;
    return bp_header_format_version(h);
}

static void peek_release(peek_t *p)
{
    if (p->held != NULL && !p->used && p->real.close != NULL) p->real.close(p->real.user, p->held);
    p->held = NULL;
}

/* Hold the last stream open for whichever reader the caller selects. */
static int peek_source(const bp_volume_source_t *src, peek_t *p,
                       bp_volume_source_t *wrapped)
{
    p->real = *src;
    wrapped->open = peek_open;
    wrapped->close = peek_close;
    wrapped->user = p;
    return peek_version(p);
}

#endif
