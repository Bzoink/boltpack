/*
 * archiver_enc.h -- reader for encrypted archives (format 8)
 *
 * ANSI C (C89/C90) only.
 *
 * Format 8 is format 7 with sealed structures (docs: work/encryption-format-draft.md until
 * phase 9 moves it to docs/encryption.md).  This module reads volume sets through the same
 * bp_volume_source_t interface and callbacks as the format 7 functions of archiver.h, plus a
 * secret.  It is not yet reached from the format 7 entry points: version dispatch, the
 * "allow plaintext" flag and the frontends are later phases.  A volume of another format
 * version is refused here (format 7 with BP_ERR_NOT_ENCRYPTED, others with BP_ERR_VERSION).
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#ifndef BP_ARCHIVER_ENC_H
#define BP_ARCHIVER_ENC_H

#include "archiver.h"
#include "crypto/bp_crypto.h"

/* Status codes of the encryption layer (draft section 8).  They will move to bp_types.h
 * with the frontend message tables in phase 4. */
#ifndef BP_ERR_PASSWORD
#define BP_ERR_PASSWORD           -18 /* wrong or missing secret (or a key header altered) */
#define BP_ERR_UNSUPPORTED_CIPHER -19 /* unknown or unbuilt (kdf, aead) pair, or a cost above the limits */
#define BP_ERR_NOT_ENCRYPTED      -20 /* a secret was given but the archive is format 7 */
#endif

typedef struct {
    const bp_uint8       *secret;      /* kdf 0: the 32-byte key; kdf 1: the password bytes (D19) */
    bp_uint32             secret_len;
    const bp_kdf_limits  *limits;      /* NULL = the defaults of draft 8 */
} bp_enc_params_t;

typedef struct {
    bp_uint64  set_id;
    bp_uint16  volume_count;
    bp_uint32  entry_count;
    bp_uint32  revision;       /* the end record's revision (0 when the set was created) */
    bp_uint32  table_chunks;   /* table chunk frames present */
    bp_uint8   kdf;            /* BP_KDF_* */
    bp_uint8   aead;           /* BP_SUITE_* */
    bp_uint8   creator_os, creator_cpu, creator_ver_major, creator_ver_minor;
    bp_uint64  total_original;
    bp_uint64  total_compressed;   /* sum of the entries' frame sizes (draft 6) */
    bp_uint64  last_volume_size;
} bp_enc_info_t;

/* The stream to return from an extract callback for a dry run of this module. */
bp_io_t *bp_enc_dry_run_stream(void);

/* Same contracts as bp_archive_list_volumes, bp_archive_info_volumes, bp_archive_extract_volumes
 * and bp_archive_test_volumes (archiver.h).  list and info read the table only: they attest the
 * authenticated table, not the entries' frames (draft 8).  extract and test read and verify every
 * entry.  An entry is reported as read (done status BP_OK, test result BP_OK) only after its commit and
 * trailer have been verified; plaintext already written to the output stream is provisional. */
int bp_enc_list_volumes(const bp_volume_source_t *src, const bp_enc_params_t *par,
                        bp_list_fn fn, void *user_data);
int bp_enc_info_volumes(const bp_volume_source_t *src, const bp_enc_params_t *par,
                        bp_enc_info_t *info);
int bp_enc_extract_volumes(const bp_volume_source_t *src, const bp_enc_params_t *par,
                           bp_extract_fn open_fn, bp_extract_done_status_fn done_fn,
                           bp_progress_fn progress_fn, void *user_data);
int bp_enc_test_volumes(const bp_volume_source_t *src, const bp_enc_params_t *par,
                        bp_test_fn fn, void *user_data,
                        bp_progress_fn progress_fn, void *progress_data);

#endif /* BP_ARCHIVER_ENC_H */
