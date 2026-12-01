/*
 * Micro reader integration shared by the full and Mini archivers. A private
 * copy of the wire reader keeps native build projects on one archiver source.
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#ifndef BP_ARCHIVE_MICRO_READ_H
#define BP_ARCHIVE_MICRO_READ_H

#include "archive_peek.h"

#define MU_HOST_IO
#define MU_READER_API static
#if !defined(BP_MICRO_READER_MINI) || !defined(SIZEOF_INT) || SIZEOF_INT >= 4
#define MU_WRITER_API static
#endif
#include "micro/micro_crc.c"
#include "micro/micro_dec.c"
#undef MU_READER_API
#undef MU_HOST_IO

#ifdef BP_MICRO_READER_MINI
typedef bp_mini_entry_t micro_entry_t;
typedef bp_mini_archive_info_t micro_info_t;
typedef bp_mini_list_fn micro_list_fn;
typedef bp_mini_test_fn micro_test_fn;
typedef bp_mini_extract_fn micro_extract_fn;
typedef bp_mini_extract_done_status_fn micro_done_fn;
typedef bp_mini_extract_done_fn micro_done_legacy_fn;
#define MICRO_DISCARD_STREAM NULL
#define MICRO_METHOD_UNKNOWN 4U
#else
typedef bp_entry_t micro_entry_t;
typedef bp_archive_info_t micro_info_t;
typedef bp_list_fn micro_list_fn;
typedef bp_test_fn micro_test_fn;
typedef bp_extract_fn micro_extract_fn;
typedef bp_extract_done_status_fn micro_done_fn;
typedef bp_extract_done_fn micro_done_legacy_fn;
#define MICRO_DISCARD_STREAM bp_archive_dry_run_stream()
#define MICRO_METHOD_UNKNOWN 7U
#endif

typedef struct {
    micro_list_fn list;
    micro_info_t *info;
    micro_test_fn test;
    micro_extract_fn open;
    micro_done_fn done;
    micro_done_legacy_fn done_legacy;
    bp_progress_fn progress;
    void *user;
    void *progress_data;
    int list_only;
} micro_read_params_t;

static int micro_status(int status)
{
    switch (status) {
    case MU_OK:              return BP_OK;
    case MU_ERR_NOT_ARCHIVE: return BP_ERR_MAGIC;
    case MU_ERR_VERSION:     return BP_ERR_VERSION;
    case MU_ERR_CHECKSUM:    return BP_ERR_CHECKSUM;
    case MU_ERR_UNSUPPORTED: return BP_ERR_UNSUPPORTED_FEATURE;
    case MU_ERR_METHOD:      return BP_ERR_UNSUPPORTED_METHOD;
    case MU_ERR_TRUNCATED:   return BP_ERR_TRUNCATED;
    case MU_ERR_BLOCK_SIZE:  return BP_ERR_OVERFLOW;
    case MU_ERR_IO:          return BP_ERR_IO;
    case MU_ERR_ARG:         return BP_ERR_INVALID_ARG;
    case MU_ERR_ABORTED:     return BP_ERR_ABORTED;
    default:                 return BP_ERR_CORRUPT;
    }
}

typedef struct micro_name_s {
    struct micro_name_s *next;
    bp_uint32 hash;
    int is_dir;
    char name[1];
} micro_name_t;

#define MICRO_NAME_BUCKETS 256U

static int micro_add_name(micro_name_t **names, const mu_u8 *name, unsigned len, int is_dir)
{
    bp_uint32 hash = 2166136261UL;
    char folded[MU_NAME_MAX + 1U];
    unsigned i, bucket;
    micro_name_t *item;

    /* A drive-like name is ambiguous on several target filesystems. */
    if (len > 1U && name[1] == 0x3AU) return BP_ERR_PARTIAL;
    for (i = 0; i < len; i++) {
        unsigned c = name[i];
        if (c >= 0x41U && c <= 0x5AU) c += 0x20U;
        folded[i] = (char)c;
        hash = ((hash ^ c) * 16777619UL) & 0xFFFFFFFFUL;
    }
    folded[len] = '\0';
    bucket = (unsigned)hash & (MICRO_NAME_BUCKETS - 1U);
    for (i = 0; i < MICRO_NAME_BUCKETS; i++) {
        for (item = names[i]; item != NULL; item = item->next) {
            size_t old_len = strlen(item->name);
            size_t common = old_len < len ? old_len : len;
            if (item->hash == hash && strcmp(item->name, folded) == 0)
                return BP_ERR_PARTIAL;
            if (memcmp(item->name, folded, common) == 0) {
                if (old_len < len && item->name[old_len] == '\0' && folded[old_len] == '/' && !item->is_dir)
                    return BP_ERR_PARTIAL;
                if (len < old_len && folded[len] == '\0' && item->name[len] == '/' && !is_dir)
                    return BP_ERR_PARTIAL;
            }
        }
    }
    item = (micro_name_t *)malloc(sizeof *item + len);
    if (item == NULL) return BP_ERR_NOMEM;
    memcpy(item->name, folded, len + 1U);
    item->hash = hash;
    item->is_dir = is_dir;
    item->next = names[bucket];
    names[bucket] = item;
    return BP_OK;
}

static void micro_free_names(micro_name_t **names)
{
    unsigned i;
    for (i = 0; i < MICRO_NAME_BUCKETS; i++) {
        micro_name_t *item = names[i];
        while (item != NULL) {
            micro_name_t *next = item->next;
            free(item);
            item = next;
        }
    }
    free(names);
}

typedef struct {
    const micro_read_params_t *params;
    bp_io_t *in;
    bp_io_t *out;
    micro_entry_t entry;
    char name[MU_NAME_MAX + 1U];
    mu_reader_t port;
    bp_uint64 bytes_read;
    bp_progress_t progress;
    int fatal;
    int partial;
    micro_name_t **names;
} micro_reader_t;

static unsigned micro_read(void *user, mu_u8 *buf, unsigned n)
{
    micro_reader_t *r = (micro_reader_t *)user;
    unsigned got = 0;
    while (got < n && r->fatal == BP_OK) {
        long read = r->in->read(r->in->handle, buf + got, n - got);
        if (read < 0 || read > (long)(n - got)) r->fatal = BP_ERR_IO;
        if (read <= 0 || r->fatal != BP_OK) break;
        got += (unsigned)read;
    }
    r->bytes_read = bp_u64_add(r->bytes_read, bp_u64_from_u32(got));
    return got;
}

static int micro_begin(void *user, const mu_u8 *name, unsigned len, mu_u32 size, int method, int type)
{
    micro_reader_t *r = (micro_reader_t *)user;
    const micro_read_params_t *p = r->params;
    if (r->names != NULL) {
        r->fatal = micro_add_name(r->names, name, len, type == MU_ENTRY_DIR);
        if (r->fatal == BP_OK) {
            if (r->progress.file_count == 0xFFFFFFFFUL) r->fatal = BP_ERR_OVERFLOW;
            else {
                r->progress.file_count++;
                r->progress.archive_orig_total = bp_u64_add(r->progress.archive_orig_total,
                                                             bp_u64_from_u32((bp_uint32)size));
            }
        }
        return r->fatal == BP_OK ? MU_OUT_SKIP : MU_OUT_ABORT;
    }
    memcpy(r->name, name, len);
    r->name[len] = '\0';
    r->entry.name = r->name;
    r->entry.name_len = (bp_uint16)len;
    r->entry.original_size = bp_u64_from_u32((bp_uint32)size);
    r->entry.compressed_size = bp_u64_from_u32(0);
    r->entry.block_size = 1U << r->port.code;
    r->entry.entry_type = type == MU_ENTRY_DIR ? BP_TYPE_DIR : BP_TYPE_DATA;
    r->entry.method = (bp_uint8)method;
    if (p->list_only || p->info != NULL) return MU_OUT_SKIP;

    r->progress.file_name = r->name;
    r->progress.file_orig_size = r->entry.original_size;
    r->progress.file_bytes_done = bp_u64_from_u32(0);
    if (p->progress != NULL && p->progress(&r->progress, p->progress_data) != 0)
        return MU_OUT_ABORT;

    if (p->open != NULL && method <= MU_METHOD_LITE) {
        r->out = p->open(&r->entry, p->user);
        if (r->out == NULL && r->entry.entry_type != BP_TYPE_DIR) r->partial = 1;
    }
    return MU_OUT_EXTRACT;  /* verify even when the frontend skips writing */
}

static int micro_write(void *user, const mu_u8 *buf, unsigned n)
{
    micro_reader_t *r = (micro_reader_t *)user;
    if (r->out != NULL && r->out != MICRO_DISCARD_STREAM &&
        (r->out->write == NULL || r->out->write(r->out->handle, buf, n) != (long)n))
        return 1;
    r->progress.file_bytes_done = bp_u64_add(r->progress.file_bytes_done, bp_u64_from_u32(n));
    if (r->params->progress != NULL &&
        r->params->progress(&r->progress, r->params->progress_data) != 0) {
        r->fatal = BP_ERR_ABORTED;
        return 1;
    }
    return 0;
}

static void micro_end(void *user, int status, mu_u32 compressed)
{
    micro_reader_t *r = (micro_reader_t *)user;
    const micro_read_params_t *p = r->params;
    int rc = r->fatal != BP_OK ? r->fatal : micro_status(status);
    if (r->names != NULL) return;
    r->entry.compressed_size = bp_u64_from_u32((bp_uint32)compressed);
    if (p->info != NULL) {
        micro_info_t *info = p->info;
        unsigned method = r->entry.method <= MU_METHOD_LITE ? r->entry.method : MICRO_METHOD_UNKNOWN;
        if (info->entry_count == 0xffffffffUL) {
            r->fatal = BP_ERR_OVERFLOW;
            return;
        }
        info->entry_count++;
        if (r->entry.entry_type == BP_TYPE_DIR) info->dir_count++;
        else {
            info->file_count++;
            info->method_counts[method]++;
        }
        info->total_original = bp_u64_add(info->total_original, r->entry.original_size);
        info->total_compressed = bp_u64_add(info->total_compressed, r->entry.compressed_size);
    } else if (p->list_only) {
        if (p->list != NULL && p->list(&r->entry, p->user) != 0) r->fatal = BP_ERR_ABORTED;
    } else {
        if (p->test != NULL) p->test(&r->entry, rc, p->user);
        if (r->out != NULL && r->out != MICRO_DISCARD_STREAM && p->done != NULL) {
            int done = p->done(&r->entry, r->out, rc, p->user);
            if (done == BP_ERR_PARTIAL) r->partial = 1;
            else if (done != BP_OK && r->fatal == BP_OK) r->fatal = done;
        }
        else if (r->out != NULL && r->out != MICRO_DISCARD_STREAM && p->done_legacy != NULL)
            p->done_legacy(&r->entry, r->out, p->user);
        r->out = NULL;
        r->progress.file_index++;
        if (rc == BP_OK)
            r->progress.archive_orig_done = bp_u64_add(r->progress.archive_orig_done, r->entry.original_size);
    }
}

static int micro_read_volumes(const bp_volume_source_t *src, const micro_read_params_t *params)
{
    mu_u8 *inbuf, *outbuf;
    micro_reader_t reader;
    int rc;

    memset(&reader, 0, sizeof reader);
    reader.params = params;
    reader.in = src->open(src->user, BP_VOLUME_LAST_REQUEST, BP_OK);
    if (reader.in == NULL) return BP_ERR_VOLUME;
    if (params->info != NULL) memset(params->info, 0, sizeof *params->info);
    reader.port.user = &reader;
    reader.port.read = micro_read;
    reader.port.begin = micro_begin;
    reader.port.write = micro_write;
    reader.port.end = micro_end;
    inbuf = (mu_u8 *)malloc(MU_BUF_SIZE);
    outbuf = params->list_only || params->info != NULL ? inbuf : (mu_u8 *)malloc(MU_BUF_SIZE);
    if (inbuf == NULL || outbuf == NULL) rc = BP_ERR_NOMEM;
    else if (reader.in->read == NULL) rc = BP_ERR_INVALID_ARG;
    else {
        rc = BP_OK;
        if (params->open != NULL) {
            /* Check the whole framing and name set before extraction. Use
             * the same open stream for the second pass. */
            reader.names = (micro_name_t **)calloc(MICRO_NAME_BUCKETS, sizeof *reader.names);
            if (reader.names == NULL) rc = BP_ERR_NOMEM;
            else {
                rc = micro_status(mu_extract(&reader.port, inbuf, inbuf));
                micro_free_names(reader.names);
                reader.names = NULL;
            }
            if (rc == BP_OK && (reader.in->seek == NULL ||
                               reader.in->seek(reader.in->handle, 0, 0) != 0))
                rc = BP_ERR_IO;
            reader.bytes_read = bp_u64_from_u32(0);
        }
        if (rc == BP_OK) rc = micro_status(mu_extract(&reader.port, inbuf, outbuf));
    }
    if (outbuf != inbuf) free(outbuf);
    free(inbuf);
    if (src->close != NULL) src->close(src->user, reader.in);
    if (reader.fatal != BP_OK) return reader.fatal;
    if (rc == BP_OK && params->info != NULL) {
        params->info->version = reader.port.version;
        params->info->volume_count = 1;
        params->info->archive_size = reader.bytes_read;
    }
    return rc == BP_OK && reader.partial ? BP_ERR_PARTIAL : rc;
}

static int micro_list_volumes(const bp_volume_source_t *src, micro_list_fn fn, void *user)
{
    micro_read_params_t params;
    memset(&params, 0, sizeof params);
    params.list_only = 1;
    params.list = fn;
    params.user = user;
    return micro_read_volumes(src, &params);
}

static int micro_info_volumes(const bp_volume_source_t *src, micro_info_t *info)
{
    micro_read_params_t params;
    memset(&params, 0, sizeof params);
    params.info = info;
    return micro_read_volumes(src, &params);
}

static int micro_extract_volumes(const bp_volume_source_t *src, micro_extract_fn open_fn,
                                 micro_done_legacy_fn done_fn, micro_done_fn status_fn,
                                 bp_progress_fn progress_fn, void *user)
{
    micro_read_params_t params;
    memset(&params, 0, sizeof params);
    params.open = open_fn;
    params.done = status_fn;
    params.done_legacy = done_fn;
    params.progress = progress_fn;
    params.user = user;
    params.progress_data = user;
    return micro_read_volumes(src, &params);
}

static int micro_test_volumes(const bp_volume_source_t *src, micro_test_fn fn, void *user,
                               bp_progress_fn progress_fn, void *progress_data)
{
    micro_read_params_t params;
    memset(&params, 0, sizeof params);
    params.test = fn;
    params.user = user;
    params.progress = progress_fn;
    params.progress_data = progress_data;
    return micro_read_volumes(src, &params);
}

#undef MICRO_DISCARD_STREAM
#undef MICRO_METHOD_UNKNOWN
#undef MU_READER_PARAM
#undef MU_WRITER_PARAM
#endif
