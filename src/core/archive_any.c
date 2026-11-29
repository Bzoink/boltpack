/*
 * archive_any.c -- one set of entry points for format 7 and format 8 archives, see archive_any.h
 *
 * ANSI C (C89/C90) only.
 *
 * The format version is read from the last volume's header (the volume every operation opens first).
 * That stream is kept open and handed to the reader that is chosen, so a source that prompts for volumes
 * is not asked twice for the last one.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#include <stdlib.h>
#include <string.h>

#include "archive_any.h"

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
            p->real.close(p->real.user, p->held);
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
        io->read(io->handle, h, 6) != 6 ||
        h[0] != BP_MAGIC_0 || h[1] != BP_MAGIC_1 || h[2] != BP_MAGIC_2 || h[3] != BP_MAGIC_3)
        return 0;
    return (int)bp_read_le16(h + 4);
}

static void peek_release(peek_t *p)
{
    if (p->held != NULL && !p->used && p->real.close != NULL) p->real.close(p->real.user, p->held);
    p->held = NULL;
}

/* Decide who reads the set.  *enc is 1 for format 8; a refusal is returned as a status. */
static int route(const bp_volume_source_t *src, const bp_any_params_t *par, peek_t *pk, bp_volume_source_t *wrapped, int *enc)
{
    int ver;

    *enc = 0;
    memset(pk, 0, sizeof *pk);
    pk->real = *src;
    ver = peek_version(pk);
    wrapped->open = peek_open;
    wrapped->close = peek_close;
    wrapped->user = pk;
    if (ver == 8) {
        *enc = 1;
        return BP_OK;
    }
    if (ver == BP_FORMAT7_VERSION && par != NULL && par->secret != NULL && !par->allow_plaintext) {
        peek_release(pk);
        return BP_ERR_NOT_ENCRYPTED;
    }
    return BP_OK;     /* format 7, or something the format 7 reader will name */
}

static void to_enc_params(const bp_any_params_t *par, bp_enc_params_t *ep)
{
    memset(ep, 0, sizeof *ep);
    if (par != NULL) {
        ep->secret = par->secret;
        ep->secret_len = par->secret_len;
        ep->limits = par->limits;
    }
}

int bp_any_list_volumes(const bp_volume_source_t *src, const bp_any_params_t *par, bp_list_fn fn, void *user_data)
{
    peek_t pk;
    bp_volume_source_t w;
    bp_enc_params_t ep;
    int enc, rc;

    if (src == NULL || src->open == NULL || fn == NULL) return BP_ERR_INVALID_ARG;
    rc = route(src, par, &pk, &w, &enc);
    if (rc != BP_OK) return rc;
    to_enc_params(par, &ep);
    rc = enc ? bp_enc_list_volumes(&w, &ep, fn, user_data) : bp_archive_list_volumes(&w, fn, user_data);
    peek_release(&pk);
    return rc;
}

int bp_any_info_volumes(const bp_volume_source_t *src, const bp_any_params_t *par, bp_archive_info_t *info,
                        bp_uint32 *sidecar_count)
{
    peek_t pk;
    bp_volume_source_t w;
    bp_enc_params_t ep;
    int enc, rc;

    if (src == NULL || src->open == NULL || info == NULL) return BP_ERR_INVALID_ARG;
    rc = route(src, par, &pk, &w, &enc);
    if (rc != BP_OK) return rc;
    if (!enc) {
        rc = bp_archive_info_volumes(&w, info, sidecar_count);
    } else {
        bp_enc_info_t ei;
        int k;
        if (sidecar_count != NULL) *sidecar_count = 0;
        memset(info, 0, sizeof *info);
        to_enc_params(par, &ep);
        rc = bp_enc_info_volumes(&w, &ep, &ei);
        if (rc == BP_OK) {
            info->version = 8;
            info->file_count = ei.entry_count;
            info->entry_count = ei.entry_count;
            info->dir_count = ei.dir_count;
            info->creator_os = ei.creator_os;
            info->creator_cpu = ei.creator_cpu;
            info->creator_ver_major = ei.creator_ver_major;
            info->creator_ver_minor = ei.creator_ver_minor;
            info->archive_size = ei.last_volume_size;
            info->total_original = ei.total_original;
            info->total_compressed = ei.total_compressed;
            info->volume_count = ei.volume_count;
            info->set_id = ei.set_id;
            for (k = 0; k < 8; k++) info->method_counts[k] = ei.method_counts[k];
            if (sidecar_count != NULL) *sidecar_count = ei.sidecar_count;
        }
    }
    peek_release(&pk);
    return rc;
}

int bp_any_extract_volumes(const bp_volume_source_t *src, const bp_any_params_t *par, bp_extract_fn open_fn,
                           bp_extract_done_status_fn done_fn, bp_progress_fn progress_fn, void *user_data)
{
    peek_t pk;
    bp_volume_source_t w;
    bp_enc_params_t ep;
    int enc, rc;

    if (src == NULL || src->open == NULL) return BP_ERR_INVALID_ARG;
    rc = route(src, par, &pk, &w, &enc);
    if (rc != BP_OK) return rc;
    to_enc_params(par, &ep);
    rc = enc ? bp_enc_extract_volumes(&w, &ep, open_fn, done_fn, progress_fn, user_data)
             : bp_archive_extract_volumes(&w, open_fn, done_fn, progress_fn, user_data);
    peek_release(&pk);
    return rc;
}

int bp_any_test_volumes(const bp_volume_source_t *src, const bp_any_params_t *par, bp_test_fn fn, void *user_data,
                        bp_progress_fn progress_fn, void *progress_data)
{
    peek_t pk;
    bp_volume_source_t w;
    bp_enc_params_t ep;
    int enc, rc;

    if (src == NULL || src->open == NULL) return BP_ERR_INVALID_ARG;
    rc = route(src, par, &pk, &w, &enc);
    if (rc != BP_OK) return rc;
    to_enc_params(par, &ep);
    rc = enc ? bp_enc_test_volumes(&w, &ep, fn, user_data, progress_fn, progress_data)
             : bp_archive_test_volumes(&w, fn, user_data, progress_fn, progress_data);
    peek_release(&pk);
    return rc;
}
