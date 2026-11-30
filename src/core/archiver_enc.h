/*
 * archiver_enc.h -- reader for encrypted archives (format 8)
 *
 * ANSI C (C89/C90) only.
 *
 * Format 8 is format 7 with sealed structures (docs/encryption.md; "the draft" in older comments
 * means that document).  This module reads and writes volume sets through the same
 * bp_volume_source_t interface and callbacks as the format 7 functions of archiver.h, plus a
 * secret.  Applications normally reach it through archive_any.h, which dispatches on the format
 * version and applies the "allow plaintext" rule.  A volume of another format version is
 * refused here (format 7 with BP_ERR_NOT_ENCRYPTED, others with BP_ERR_VERSION).
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#ifndef BP_ARCHIVER_ENC_H
#define BP_ARCHIVER_ENC_H

#include "archiver.h"
#include "crypto/bp_crypto.h"

/* The status codes of the encryption layer (BP_ERR_PASSWORD to BP_ERR_KEY_BUDGET, -18 to -22) are in bp_types.h. */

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
    bp_uint32  dir_count;      /* entries of type directory */
    bp_uint32  sidecar_count;  /* entries of type metadata or resource fork */
    bp_uint32  method_counts[8]; /* by compression method, directories not counted */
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

/* The reader keeps the last derived key set (the key header, the secret and the limits it came from) so that a command which opens a set
 * several times runs the key derivation once; this forgets it (wipes it).  Call it when the secret is no longer needed. */
void bp_enc_forget_keys(void);
#ifdef BP_CRYPTO_TESTING
bp_uint32 bp_enc_test_max_entries(bp_uint32 hi, bp_uint32 lo);   /* tests: the entry_count bound for a table_size */
unsigned bp_enc_test_kdf_runs(void);      /* tests: how many key derivations have really run */
#endif

#ifdef BPR_ENCRYPTION
/* Recovery can authenticate an end record and table independently of the
 * entry frames. A failed table read can still leave an authenticated end. */
typedef int (*bp_enc_record_fn)(const bp_entry_t *, bp_uint32, const bp_uint8 *, void *);
typedef struct {
    bp_uint16 count, table_volume;
    bp_uint64 offset, table_offset, table_size, total_original;
    bp_uint32 table_crc, entry_count;
} bp_enc_recovery_end;
int bp_enc_recovery_table(const bp_volume_source_t *src, const bp_enc_params_t *par,
                          bp_enc_record_fn fn, void *user, bp_enc_recovery_end *end);
int bp_enc_recovery_keys(bp_keys *keys, const bp_keyparams *kp, const bp_uint8 *keyhdr,
                         bp_uint64 set_id, const bp_enc_params_t *par);
#endif

/* ---- writing (draft sections 3 to 7, 9) ------------------------------------------------------ */

/* A writer for one archive, written to a stream (one volume) or to a volume set through a bp_volume_sink_t.
 * Frames are sealed in archive order with bp_frame_seal (the entropy pool, or the test hook), as the entries
 * are added; placement follows the draft (a frame is never split across volumes; a block that does not fit
 * is shortened to fill the volume when at least eov_min bytes remain).  After any error the writer is
 * unusable: bp_enc_close abandons the set (the sink's finish() gets a failure status for the open volume).
 * Append follows in the next step. */
typedef struct bp_enc_writer bp_enc_writer_t;

typedef struct {
    int           aead;           /* BP_SUITE_S1 or BP_SUITE_S2 */
    bp_uint8      kdf;            /* BP_KDF_NONE or BP_KDF_ARGON2ID */
    bp_uint8      norm_version;   /* 1 with Argon2id, else 0 */
    bp_uint8      lanes;
    bp_uint32     m_cost_kib;
    bp_uint16     t_cost;
    const bp_uint8 *secret;       /* kdf 0: the 32-byte key; kdf 1: the normalised password bytes */
    bp_uint32     secret_len;
    bp_uint32     block_size;     /* 0 = the largest the suite allows, up to 32 KiB */
    bp_uint32     chunk_limit;    /* plaintext bytes of a table chunk; 0 = the suite's limit (tests use less) */
    bp_uint64     set_id;         /* zero: drawn from the entropy pool */
    const bp_uint8 *salt;         /* 16 bytes, or NULL: drawn from the entropy pool */
    bp_uint8      creator[4];     /* creator_os, creator_cpu, version major and minor (informational) */
    const bp_volume_sink_t *sink; /* NULL: write one volume to the stream given to bp_enc_create */
    bp_uint64     volume_size;    /* with a sink: the largest volume file (header and trailer included); zero = unlimited */
    bp_uint32     eov_min;        /* shorten a block to end a volume when at least this much body space remains (0 = 512) */
} bp_enc_create_t;

/* io: the output stream, or NULL when p->sink is set (the writer then creates volume 0 itself). */
int  bp_enc_create(bp_enc_writer_t **w, bp_io_t *io, const bp_enc_create_t *p);
/* Store a file (method 0): the payload is read from file_io (file_size bytes); NULL for entries without data. */
int  bp_enc_add_entry(bp_enc_writer_t *w, const char *name, bp_uint8 entry_type, bp_uint8 platform,
                      bp_io_t *file_io, bp_uint64 file_size, bp_uint64 mtime, bp_uint16 flags);
/* The block size (a divisor of the payload split) of the entries added from now on; it starts as
 * bp_enc_create_t.block_size.  The suite's limit applies (draft 8.1). */
int  bp_enc_set_block_size(bp_enc_writer_t *w, bp_uint32 block_size);
/* The compression method of the entries added from now on: BP_METHOD_STORED (the default),
 * BP_METHOD_BOLTLITE, BP_METHOD_BOLTLZ or BP_METHOD_FLUFF (level as in format 7: 0 = default), in a build with
 * the codecs (BP_ENC_CODECS); anything else is BP_ERR_UNSUPPORTED_METHOD.  A block that saves less than 1% is stored raw, as in format 7; a block
 * that does not fit the space left in a volume is cut: the first part is written raw to fill the volume and
 * the rest begins the next block (for Fluff, whose blocks share a history, the rest of that block becomes blocks of its own). */
int  bp_enc_set_method(bp_enc_writer_t *w, bp_uint8 method, bp_uint8 level);
/* The sizes of the entry just added: its original size and the bytes its frames take (the sum of their
 * stored sizes, what the table calls compressed_size). */
int  bp_enc_last_entry(const bp_enc_writer_t *w, bp_uint64 *original, bp_uint64 *stored);
/* The CRC-32 of the original bytes of the entry just added (a frontend that read the source twice compares it with its own). */
int  bp_enc_last_crc(const bp_enc_writer_t *w, bp_uint32 *crc);

/* Fill creator[4] (os, cpu, version major, minor) for this build, as the format 7 writer does; a writer whose
 * bp_enc_create_t.creator is all zero does this itself. */
void bp_enc_detect_creator(bp_uint8 creator[4]);
int  bp_enc_finalize(bp_enc_writer_t *w);

/* Append to a single-volume archive in place (draft 9, format 7 section 9.5).  io must be readable, writable
 * and seekable.  The set is read and verified in full first (a failed verification, a wrong secret, a set of
 * more than one volume: the same statuses as the reader, BP_ERR_VOLUME for several volumes); then the writer
 * is positioned where the old table began, keeps the key header, set ID and salt, and the table chunks keep
 * their records.  Add entries with bp_enc_add_entry and finish with bp_enc_finalize: the new table and end
 * structure carry revision + 1.  A set that has reached the key-use budget (draft 9.1) must be rewritten
 * (BP_ERR_KEY_BUDGET, also for revision 4,096).  Nothing is written if the verification fails. */
typedef struct {
    const bp_uint8 *secret;       /* the key (kdf 0) or the password bytes (kdf 1) */
    bp_uint32       secret_len;
    bp_uint32       block_size;   /* as bp_enc_create_t */
    bp_uint32       chunk_limit;  /* as bp_enc_create_t */
} bp_enc_append_t;

int  bp_enc_open_append(bp_enc_writer_t **w, bp_io_t *io, const bp_enc_append_t *p);

/* After a successful bp_enc_finalize on a stream writer: the archive's size in bytes (the caller truncates
 * a file that was appended to in place when the new archive is shorter; it never is, unless nothing was added). */
int  bp_enc_output_size(const bp_enc_writer_t *w, bp_uint64 *size);
void bp_enc_close(bp_enc_writer_t *w);

#endif /* BP_ARCHIVER_ENC_H */
