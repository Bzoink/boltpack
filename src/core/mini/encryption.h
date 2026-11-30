/*
 * Format 8 integration for the Mini archiver. Included by archiver.c.
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#ifndef BP_MINI_ENCRYPTION_H
#define BP_MINI_ENCRYPTION_H

#include "../archiver_enc.h"
#include "../archive_peek.h"

static bp_enc_params_t mini_secret;
static int mini_encrypt;
static int mini_allow_plain;

void bp_mini_archive_set_encryption(const bp_uint8 *key, int encrypt, int allow_plain)
{
    bp_enc_forget_keys();
    mini_secret.secret = key;
    mini_secret.secret_len = key != NULL ? 32U : 0U;
    mini_encrypt = encrypt;
    mini_allow_plain = allow_plain;
}

static int mini_enc_create(bp_mini_archive_t *ar, bp_io_t *io,
                           const bp_volume_sink_t *sink, bp_uint32 limit)
{
    bp_enc_create_t p;
    int rc;

    if (mini_secret.secret == NULL) return BP_ERR_PASSWORD;
    memset(&p, 0, sizeof p);
    p.aead = BP_SUITE_S2;
    p.kdf = BP_KDF_NONE;
    p.secret = mini_secret.secret;
    p.secret_len = mini_secret.secret_len;
    p.block_size = ar->block_size;
    p.creator[0] = ar->creator_os;
    p.creator[1] = ar->creator_cpu;
    p.creator[2] = BP_VERSION_MAJOR;
    p.creator[3] = BP_VERSION_MINOR;
    p.sink = sink;
    p.volume_size = bp_u64_from_u32(limit);
    rc = bp_enc_create(&ar->enc, io, &p);
    if (rc == BP_OK) rc = bp_enc_set_method(ar->enc, ar->method, 0);
    if (rc != BP_OK) {
        bp_enc_close(ar->enc);
        ar->enc = NULL;
    } else {
        ar->vol_open = 1;
    }
    return rc;
}

static int mini_enc_add(bp_mini_archive_t *ar, const char *name,
                        bp_uint8 type, bp_uint8 platform, bp_io_t *io,
                        bp_uint64 size, bp_uint64 mtime, bp_uint16 flags)
{
    bp_mini_entry_t *last = &ar->last_encrypted_entry;
    int rc = bp_enc_add_entry(ar->enc, name, type, platform, io, size, mtime, flags);
    if (rc != BP_OK) return rc;
    memset(last, 0, sizeof *last);
    (void)bp_enc_last_entry(ar->enc, &last->original_size, &last->compressed_size);
    (void)bp_enc_last_crc(ar->enc, &last->checksum);
    last->entry_type = type;
    last->method = ar->method;
    last->checksum_type = BP_CKSUM_CRC32;
    ar->entries_written++;
    return BP_OK;
}

static void mini_enc_entry(bp_mini_entry_t *out, const bp_entry_t *in)
{
    out->name = in->name;
    out->name_len = in->name_len;
    out->original_size = in->original_size;
    out->compressed_size = in->compressed_size;
    out->checksum = in->checksum;
    out->method = in->method;
    out->checksum_type = in->checksum_type;
    out->block_size = in->block_size;
    out->entry_type = in->entry_type;
    out->platform = in->platform;
    out->mtime = in->mtime;
    out->flags = in->flags;
    out->offset = in->offset;
    out->volume = in->volume;
}

typedef struct {
    bp_mini_list_fn fn;
    void *user;
} mini_enc_list_t;

static int mini_enc_report_list(const bp_entry_t *entry, void *user)
{
    mini_enc_list_t *list = (mini_enc_list_t *)user;
    bp_mini_entry_t mini;
    if (list->fn == NULL) return 0;
    mini_enc_entry(&mini, entry);
    return list->fn(&mini, list->user);
}

static int mini_enc_info(const bp_volume_source_t *src, bp_mini_archive_info_t *info)
{
    bp_enc_info_t e;
    int rc = bp_enc_info_volumes(src, &mini_secret, &e);
    int i;
    if (rc != BP_OK) return rc;
    info->version = 8;
    info->file_count = info->entry_count = e.entry_count;
    info->creator_os = e.creator_os;
    info->creator_cpu = e.creator_cpu;
    info->creator_ver_major = e.creator_ver_major;
    info->creator_ver_minor = e.creator_ver_minor;
    info->archive_size = e.last_volume_size;
    info->dir_count = e.dir_count;
    info->volume_count = e.volume_count;
    info->total_original = e.total_original;
    info->total_compressed = e.total_compressed;
    for (i = 0; i < 5; i++) info->method_counts[i] = e.method_counts[i];
    return BP_OK;
}

typedef struct {
    bp_mini_test_fn fn;
    void *user;
} mini_enc_test_t;

static void mini_enc_report_test(const bp_entry_t *entry, int status, void *user)
{
    mini_enc_test_t *test = (mini_enc_test_t *)user;
    bp_mini_entry_t mini;
    mini_enc_entry(&mini, entry);
    test->fn(&mini, status, test->user);
}

typedef struct {
    bp_mini_extract_fn open_fn;
    bp_mini_extract_done_fn done_fn;
    bp_mini_extract_done_status_fn status_fn;
    bp_mini_metadata_fn metadata_fn;
    bp_mini_extract_directory_fn directory_fn;
    bp_metadata_sink_t metadata;
    void *user;
    int subject_ready;
} mini_enc_extract_t;

static bp_io_t *mini_enc_extract_open(const bp_entry_t *entry, void *user)
{
    mini_enc_extract_t *x = (mini_enc_extract_t *)user;
    bp_mini_entry_t mini;

    if (entry->entry_type == BP_TYPE_DIR || entry->entry_type == BP_TYPE_DATA ||
        entry->entry_type == BP_TYPE_SYMLINK)
        x->subject_ready = 0;
    if (entry->entry_type == BP_TYPE_RSRC || entry->entry_type == BP_TYPE_SYMLINK)
        return NULL;
    if (entry->entry_type == BP_TYPE_META) {
        if (entry->platform != BP_META_PORTABLE || x->metadata_fn == NULL || !x->subject_ready)
            return NULL;
        bp_metadata_sink_init(&x->metadata);
        return &x->metadata.io;
    }
    if (entry->entry_type == BP_TYPE_DIR && x->directory_fn != NULL) {
        /* The callback runs after the directory header and trailer verify. */
        bp_metadata_sink_init(&x->metadata);
        return &x->metadata.io;
    }
    if (entry->original_size.hi != 0) return NULL;
    mini_enc_entry(&mini, entry);
    return x->open_fn != NULL ? x->open_fn(&mini, x->user) : NULL;
}

static int mini_enc_extract_done(const bp_entry_t *entry, bp_io_t *out, int status, void *user)
{
    mini_enc_extract_t *x = (mini_enc_extract_t *)user;
    bp_mini_entry_t mini;
    int rc = BP_OK;

    mini_enc_entry(&mini, entry);
    if (out == &x->metadata.io) {
        if (status != BP_OK) return status;
        if (entry->entry_type == BP_TYPE_DIR) {
            rc = x->directory_fn(&mini, x->user);
            x->subject_ready = rc == BP_OK;
        } else {
            bp_portable_metadata_t parsed;
            rc = bp_metadata_parse(x->metadata.data, x->metadata.length, &parsed);
            if (rc == BP_OK || (rc == BP_ERR_PARTIAL && parsed.supported_version)) {
                int applied = x->metadata_fn(&mini, &parsed, x->user);
                if (applied != BP_OK) rc = applied;
            }
        }
    } else {
        if (x->status_fn != NULL) rc = x->status_fn(&mini, out, status, x->user);
        else if (x->done_fn != NULL) x->done_fn(&mini, out, x->user);
        if (entry->entry_type == BP_TYPE_DATA)
            x->subject_ready = status == BP_OK && (rc == BP_OK || rc == BP_ERR_PARTIAL);
    }
    return rc;
}

#endif
