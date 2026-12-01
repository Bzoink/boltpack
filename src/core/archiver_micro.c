/*
 * Connect the Micro writer to the full archiver's streams and callbacks.
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#include <stdlib.h>
#include <string.h>

#include "archiver_micro.h"
#include "boltlite.h"
#include "micro/micro.h"

static int micro_status(int status)
{
    if (status == MU_OK) return BP_OK;
    return status == MU_ERR_ARG ? BP_ERR_INVALID_ARG : BP_ERR_IO;
}

struct bp_micro_writer_s {
    mu_writer_t port;
    bp_io_t *out;
    bp_io_t *source;
    mu_u8 inbuf[MU_BUF_SIZE];
    mu_u8 outbuf[BOLTLITE_COMPRESS_BOUND(MU_BUF_SIZE)];
    void *work;
    unsigned level;
    bp_uint8 method;
    int source_error;
};

static int micro_archive_write(void *user, const mu_u8 *buf, unsigned n)
{
    bp_micro_writer_t *w = (bp_micro_writer_t *)user;
    return w->out->write(w->out->handle, buf, n) == (long)n ? 0 : 1;
}

static unsigned micro_source_read(void *user, mu_u8 *buf, unsigned n)
{
    bp_micro_writer_t *w = (bp_micro_writer_t *)user;
    unsigned got = 0;
    while (got < n) {
        long read = w->source->read(w->source->handle, buf + got, n - got);
        if (read < 0 || read > (long)(n - got)) {
            w->source_error = 1;
            break;
        }
        if (read == 0) break;
        got += (unsigned)read;
    }
    return got;
}

static unsigned micro_compress(void *user, const mu_u8 *buf, unsigned n, mu_u8 *out)
{
    bp_micro_writer_t *w = (bp_micro_writer_t *)user;
    return (unsigned)boltlite_compress_level(buf, n, out, w->work, w->level);
}

int bp_micro_create(bp_micro_writer_t **writer, bp_io_t *out, unsigned block_code,
                    bp_uint8 method, unsigned level)
{
    bp_micro_writer_t *w;
    int rc;
    *writer = NULL;
    if (out == NULL || out->write == NULL || block_code < MU_MIN_CODE || block_code > MU_MAX_CODE ||
        method > MU_METHOD_LITE || level > 2U) return BP_ERR_INVALID_ARG;
    w = (bp_micro_writer_t *)calloc(1, sizeof *w);
    if (w == NULL) return BP_ERR_NOMEM;
    w->out = out;
    w->method = method;
    w->level = level;
    if (method == MU_METHOD_LITE) {
        w->work = malloc((size_t)boltlite_level_work_size(level));
        if (w->work == NULL) { bp_micro_close(w); return BP_ERR_NOMEM; }
    }
    w->port.user = w;
    w->port.write = micro_archive_write;
    w->port.read = micro_source_read;
    w->port.compress = micro_compress;
    rc = micro_status(mu_write_begin(&w->port, block_code));
    if (rc != BP_OK) { bp_micro_close(w); return rc; }
    *writer = w;
    return BP_OK;
}

int bp_micro_add(bp_micro_writer_t *w, const char *name, bp_uint32 size, bp_io_t *source)
{
    int rc;
    size_t len = strlen(name);
    if (len > MU_NAME_MAX) return BP_ERR_NAME_TOO_LONG;
    if (source == NULL || source->read == NULL) return BP_ERR_INVALID_ARG;
    w->source = source;
    w->source_error = 0;
    rc = mu_write_entry(&w->port, (const mu_u8 *)name, (unsigned)len, size, w->method,
                        w->inbuf, w->outbuf);
    w->source = NULL;
    return w->source_error ? BP_ERR_IO : micro_status(rc);
}

int bp_micro_finish(bp_micro_writer_t *w)
{
    return micro_status(mu_write_end(&w->port));
}

void bp_micro_close(bp_micro_writer_t *w)
{
    if (w == NULL) return;
    free(w->work);
    free(w);
}
