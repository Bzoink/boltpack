/*
 * Micro writer integration for the full archiver and 32/64-bit Mini.
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#ifndef BP_ARCHIVE_MICRO_WRITE_H
#define BP_ARCHIVE_MICRO_WRITE_H

#include "boltlite.h"

#define MU_HOST_IO
#define MU_WRITER_PARAM mu_writer_t *port,
#include "micro/micro_enc.c"
#undef MU_HOST_IO
#undef MU_WRITER_PARAM
#undef MU_WRITER_API
#undef WRITE
#undef READ
#undef COMPRESS
#undef BLOCK_CODE
#undef WR

typedef struct {
    mu_writer_t port;
    bp_io_t *out;
    bp_io_t *source;
    micro_name_t **names;
    mu_u8 inbuf[MU_BUF_SIZE];
    mu_u8 outbuf[BOLTLITE_COMPRESS_BOUND(MU_BUF_SIZE)];
    void *work;
    unsigned work_level;
    bp_uint32 source_crc32;
    int error;
    int finalized;
    bp_uint64 bytes_written;
    bp_progress_t progress;
    bp_uint64 orig_before;
    bp_progress_fn progress_fn;
    void *progress_data;
} micro_writer_t;

static int micro_archive_write(void *user, const mu_u8 *buf, unsigned n)
{
    micro_writer_t *w = (micro_writer_t *)user;
    if (w->out->write(w->out->handle, buf, n) != (long)n) return 1;
    w->bytes_written = bp_u64_add(w->bytes_written, bp_u64_from_u32(n));
    return 0;
}

static unsigned micro_source_read(void *user, mu_u8 *buf, unsigned n)
{
    micro_writer_t *w = (micro_writer_t *)user;
    bp_progress_t *p = &w->progress;
    unsigned got = 0;
    if (w->source == NULL) return 0;
    while (got < n) {
        long count = w->source->read(w->source->handle, buf + got, n - got);
        if (count < 0 || count > (long)(n - got)) {
            w->error = BP_ERR_IO;
            break;
        }
        if (count == 0) break;
        got += (unsigned)count;
    }
    w->source_crc32 = MICRO_SOURCE_CRC32(w->source_crc32, buf, got);
    if (w->progress_fn != NULL && w->error == BP_OK && got == n &&
        bp_u64_cmp(p->file_bytes_done, p->file_orig_size) < 0) {
        p->file_bytes_done = bp_u64_add(p->file_bytes_done, bp_u64_from_u32(got));
        p->archive_orig_done = bp_u64_add(w->orig_before, p->file_bytes_done);
        if (w->progress_fn(p, w->progress_data) != 0) {
            w->error = BP_ERR_ABORTED;
            return 0;
        }
    }
    return got;
}

static unsigned micro_compress(void *user, const mu_u8 *buf, unsigned n, mu_u8 *out)
{
    micro_writer_t *w = (micro_writer_t *)user;
    return (unsigned)boltlite_compress_level(buf, n, out, w->work, w->work_level);
}

static void micro_writer_free(micro_writer_t *w)
{
    if (w == NULL) return;
    if (w->names != NULL) micro_free_names(w->names);
    free(w->work);
    free(w);
}

static int micro_writer_create(void **state, bp_io_t *out, bp_uint32 block_size,
                               bp_uint8 method)
{
    micro_writer_t *w;
    unsigned code = MU_MIN_CODE;
    int rc;

    if (out == NULL || out->write == NULL) return BP_ERR_INVALID_ARG;
    if (method != BP_METHOD_STORED && method != BP_METHOD_BOLTLITE)
        return BP_ERR_UNSUPPORTED_METHOD;
    while (code < MU_MAX_CODE && (1UL << code) < block_size) code++;
    if ((1UL << code) != block_size) return BP_ERR_INVALID_ARG;

    w = (micro_writer_t *)calloc(1, sizeof *w);
    if (w == NULL) return BP_ERR_NOMEM;
    w->names = (micro_name_t **)calloc(MICRO_NAME_BUCKETS, sizeof *w->names);
    if (w->names == NULL) {
        micro_writer_free(w);
        return BP_ERR_NOMEM;
    }
    w->out = out;
    w->port.user = w;
    w->port.write = micro_archive_write;
    w->port.read = micro_source_read;
    w->port.compress = micro_compress;
    rc = micro_status(mu_write_begin(&w->port, code));
    if (rc != BP_OK) {
        micro_writer_free(w);
        return rc;
    }
    *state = w;
    return BP_OK;
}

static int micro_writer_add(micro_writer_t *w, micro_entry_t *entry, const char *name,
                            bp_uint8 entry_type,
                            bp_io_t *source, bp_uint64 size,
                            bp_uint8 method, unsigned level)
{
    size_t len;
    int rc;
    char *copy;
    bp_uint32 block_size, blocks;
    bp_uint64 start;

    if (w->error != BP_OK) return w->error;
    if (w->finalized || name == NULL ||
        (entry_type != BP_TYPE_DATA && entry_type != BP_TYPE_DIR) ||
        (entry_type == BP_TYPE_DIR && (source != NULL || !bp_u64_is_zero(size))) ||
        (entry_type == BP_TYPE_DATA && (source == NULL || source->read == NULL)))
        return BP_ERR_INVALID_ARG;
    if (method != BP_METHOD_STORED && method != BP_METHOD_BOLTLITE)
        return BP_ERR_UNSUPPORTED_METHOD;
    if (size.hi != 0) return BP_ERR_OVERFLOW;
    len = strlen(name);
    if (len > MU_NAME_MAX) return BP_ERR_NAME_TOO_LONG;
    if (!mu_path_ok((const mu_u8 *)name, (unsigned)len)) return BP_ERR_INVALID_ARG;
    if (entry_type == BP_TYPE_DATA && method == BP_METHOD_BOLTLITE && (w->work == NULL || level != w->work_level)) {
        void *work = realloc(w->work, (size_t)boltlite_level_work_size(level));
        if (work == NULL) return BP_ERR_NOMEM;
        w->work = work;
        w->work_level = level;
    }
    copy = (char *)malloc(len + 1U);
    if (copy == NULL) return BP_ERR_NOMEM;
    rc = micro_add_name(w->names, (const mu_u8 *)name, (unsigned)len,
                        entry_type == BP_TYPE_DIR);
    if (rc != BP_OK) {
        free(copy);
        return rc == BP_ERR_PARTIAL ? BP_ERR_INVALID_ARG : rc;
    }
    memcpy(copy, name, len + 1U);
    start = w->bytes_written;
    w->source_crc32 = 0;
    w->source = source;
    w->progress.file_name = name;
    w->progress.file_orig_size = size;
    w->progress.file_bytes_done = bp_u64_from_u32(0);
    w->orig_before = w->progress.archive_orig_done;
    if (entry_type == BP_TYPE_DIR)
        rc = micro_status(mu_write_dir(&w->port, (const mu_u8 *)name, (unsigned)len));
    else
        rc = micro_status(mu_write_entry(&w->port, (const mu_u8 *)name, (unsigned)len,
                                        (mu_u32)size.lo, method, w->inbuf, w->outbuf));
    w->source = NULL;
    if (w->error == BP_OK) w->error = rc;
    if (w->error != BP_OK) {
        free(copy);
        return w->error;
    }
    block_size = 1UL << w->port.code;
    blocks = (size.lo >> w->port.code) + ((size.lo & (block_size - 1U)) != 0);
    memset(entry, 0, sizeof *entry);
    entry->name = copy;
    entry->name_len = (bp_uint16)len;
    entry->method = entry_type == BP_TYPE_DIR ? BP_METHOD_STORED : method;
    entry->block_size = entry_type == BP_TYPE_DIR ? 0U : block_size;
    entry->entry_type = entry_type;
    entry->original_size = size;
    entry->compressed_size = bp_u64_sub(bp_u64_sub(w->bytes_written, start),
                                       bp_u64_from_u32((bp_uint32)len + 9U + 2U * blocks));
    /* Native create paths use the source CRC-32 to detect changes. The wire
     * writer independently stores its CRC-16 in the archive. */
    entry->checksum_type = BP_CKSUM_CRC32;
    entry->checksum = w->source_crc32;
    entry->offset = start;
    return BP_OK;
}

static int micro_writer_finish(micro_writer_t *w)
{
    if (w->error != BP_OK) return w->error;
    if (w->finalized) return BP_ERR_INVALID_ARG;
    w->error = micro_status(mu_write_end(&w->port));
    w->finalized = w->error == BP_OK;
    return w->error;
}

#endif
