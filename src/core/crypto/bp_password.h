/*
 * bp_password.h -- how a password becomes the bytes given to Argon2id (format draft 5.1a, decision D19)
 *
 * ANSI C (C89/C90) only.  The reference is test/bp8_password.py; test/check_password_c.py proves this code
 * against it (the 45 vectors, every repertoire character, every starter with every mark, and random strings).
 *
 * The caller hands over text as UTF-8.  A host that reads a password in a code page (a Windows console,
 * Atari, Shift JIS, DOS) converts it to UTF-8 with its own table first; a byte its table does not define is
 * the caller's error, never a replacement character.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#ifndef BP_PASSWORD_H
#define BP_PASSWORD_H

#include "../bp_types.h"

#define BP_PASSWORD_MAX 1024U          /* bytes of UTF-8, before and after normalisation */
#define BP_NORM_VERSION 1              /* the key header's norm_version for passwords */

#define BP_PW_FROM_PROMPT 0            /* an interactive line, without its line ending */
#define BP_PW_FROM_FILE   1            /* a file's bytes: exactly one trailing CR LF or LF is dropped */

#define BP_PW_OK            0
#define BP_PW_E_ARG        -1
#define BP_PW_E_MALFORMED  -2          /* not strict UTF-8 */
#define BP_PW_E_EMPTY      -3
#define BP_PW_E_NUL        -4          /* contains U+0000 */
#define BP_PW_E_TOO_LONG   -5          /* more than BP_PASSWORD_MAX bytes before or after normalisation */
#define BP_PW_E_NOMEM      -6

/* out has room for BP_PASSWORD_MAX bytes; *out_len receives the length.  On every error out and *out_len are
 * cleared.  The checks run in this order: strict UTF-8, empty, NUL, length, then normalisation. */
int bp_password_bytes(const bp_uint8 *in, bp_uint32 in_len, int source, bp_uint8 *out, bp_uint32 *out_len);

#endif /* BP_PASSWORD_H */
