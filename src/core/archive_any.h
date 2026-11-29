/*
 * archive_any.h -- one set of entry points for unencrypted (format 7) and encrypted (format 8) archives
 *
 * ANSI C (C89/C90) only.
 *
 * A frontend that supports encryption links archive_any.c, archiver_enc.c and the crypto layer
 * (src/core/crypto) and calls these functions instead of the bp_archive_*_volumes functions of
 * archiver.h.  They look at the format version of the last volume and hand the set to the format 7
 * reader (archiver.c, unchanged) or to the format 8 reader (archiver_enc.c).  A frontend that does not
 * link them keeps the old behaviour: every shipped reader refuses version 8 with BP_ERR_VERSION.
 *
 * The rules (format draft section 8):
 *  - a format 8 set needs a secret: none given is BP_ERR_PASSWORD;
 *  - a secret given with a format 7 archive is BP_ERR_NOT_ENCRYPTED unless the caller set
 *    allow_plaintext (never a default: otherwise a plaintext replacement of an encrypted backup would
 *    satisfy a restore job that believes it decrypted something);
 *  - anything else (not an archive, another version) is reported by the format 7 reader as before.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#ifndef BP_ARCHIVE_ANY_H
#define BP_ARCHIVE_ANY_H

#include "archiver.h"
#include "archiver_enc.h"

typedef struct {
    const bp_uint8       *secret;          /* NULL if the caller has none */
    bp_uint32             secret_len;
    const bp_kdf_limits  *limits;          /* NULL = the defaults (draft 8) */
    int                   allow_plaintext; /* accept a format 7 archive although a secret was given */
} bp_any_params_t;

/* Same contracts as the bp_archive_*_volumes functions of archiver.h; par may be NULL (no secret). */
int bp_any_list_volumes(const bp_volume_source_t *src, const bp_any_params_t *par,
                        bp_list_fn fn, void *user_data);
int bp_any_info_volumes(const bp_volume_source_t *src, const bp_any_params_t *par,
                        bp_archive_info_t *info, bp_uint32 *sidecar_count);
int bp_any_extract_volumes(const bp_volume_source_t *src, const bp_any_params_t *par,
                           bp_extract_fn open_fn, bp_extract_done_status_fn done_fn,
                           bp_progress_fn progress_fn, void *user_data);
int bp_any_test_volumes(const bp_volume_source_t *src, const bp_any_params_t *par,
                        bp_test_fn fn, void *user_data,
                        bp_progress_fn progress_fn, void *progress_data);

#endif /* BP_ARCHIVE_ANY_H */
