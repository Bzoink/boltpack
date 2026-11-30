/*
 * mini_common.h -- utilities shared by all BoltPack mini frontends
 *
 * Provides:
 *   bp_io_from_file     - FILE* adapter for bp_io_t (all platforms)
 *   bp_mini_ultoa       - unsigned long to decimal string (all platforms)
 *   print_utf8_safe     - write name to stdout replacing non-ASCII with '?'
 *   bp_mini_strerror    - BP_ERR_* to human-readable string
 *   format_size64_mini  - format bp_uint64 as human-readable size string
 *   parse_block_size_mini - parse "8k"/"16k"/"32k"
 *
 *   Under __WATCOMC__ only (DOS/Win16/OS2-16):
 *   bp_io_from_handle   - file-descriptor adapter for bp_io_t
 *   bp_wstr             - write C string to file descriptor
 *   bp_wulong           - write unsigned long as decimal to fd
 *   bp_wuint3           - write unsigned int right-aligned in 3 chars to fd
 *   bp_dos_to_epoch     - DOS packed date/time -> Unix epoch (seconds)
 *   bp_epoch_to_dos     - Unix epoch -> DOS packed date/time
 *
 * ANSI C (C89/C90) only.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#ifndef BP_MINI_COMMON_H
#define BP_MINI_COMMON_H

#include "../../core/mini/archiver.h"
#include "../../core/mini/compress.h"
#include <stddef.h>
#include <stdio.h>

/* Fill a bp_io_t from a stdio FILE*.
 * Uses fread/fwrite/fseek/ftell, which accept (long) offsets.
 * Archives > 2 GB cannot be processed on platforms where long is 32 bits. */
void bp_io_from_file(bp_io_t *io, FILE *fp);

/* Return 1 for a relative archive path safe to use during extraction. */
int bp_mini_name_is_safe(const char *name);

/* Mini filename conversion uses the configured native codepage. Conversion
 * fails rather than silently substituting an unrepresentable character;
 * UTF-8-to-local conversion may return BP_ERR_NOMEM for verification storage. */
int bp_mini_local_to_utf8(const char *src, char *dst, unsigned int dst_size);
int bp_mini_utf8_to_local(const char *src, char *dst, unsigned int dst_size);

/* Scratch buffers shared by the 16-bit DOS, Windows and OS/2 directory
 * walkers. Partial allocation is released and reported as BP_ERR_NOMEM. */
typedef struct {
    char *pattern;
    char *child_fs;
    char *child_arc;
} bp_mini_path_buffers_t;
int bp_mini_path_buffers_alloc(bp_mini_path_buffers_t *buffers, size_t size);
int bp_mini_path_buffers_alloc_sized(bp_mini_path_buffers_t *buffers,
                                     unsigned int pattern_size,
                                     unsigned int child_fs_size,
                                     unsigned int child_arc_size);
void bp_mini_path_buffers_free(bp_mini_path_buffers_t *buffers);

/* Bounded projected-name preflight for case-insensitive mini filesystems.
 * Stores exact and folded component prefixes, so case aliases and
 * file/directory-prefix conflicts are refused before extraction starts. */
#define BP_MINI_PROJECTED_INDEX_MAX   128U
#define BP_MINI_PROJECTED_INDEX_BYTES 4096U
typedef struct {
    char *allocation;
    char *storage;
    unsigned count;
    unsigned used;
    unsigned short *exact_offset;
    unsigned short *folded_offset;
    unsigned char *is_directory;
} bp_mini_projected_index_t;

int bp_mini_projected_index_init(bp_mini_projected_index_t *index);
void bp_mini_projected_index_free(bp_mini_projected_index_t *index);
int bp_mini_projected_index_add(bp_mini_projected_index_t *index,
                                const char *local_path, int is_directory);
typedef struct {
    bp_mini_projected_index_t *index;
    int result;
} bp_mini_projected_preflight_t;
/* Suitable as a bp_mini_list_fn callback. */
int bp_mini_projected_name_preflight(const bp_mini_entry_t *entry,
                                     void *user_data);

/* Convert a local name to UTF-8 before writing; directory names are given the
 * canonical trailing slash required by format 6. */
int bp_mini_add_local_entry(bp_mini_archive_t *ar, const char *name,
                            bp_uint8 entry_type, bp_uint8 platform,
                            bp_io_t *file_io, bp_uint64 file_size,
                            bp_uint64 mtime, bp_uint16 flags);
/* A directory subject is canonicalized the same way as its primary entry. */
int bp_mini_add_fat_metadata(bp_mini_archive_t *ar, const char *name,
                             bp_uint8 subject_type, bp_uint8 valid, bp_uint8 value);

typedef struct bp_mini_directory_s {
    struct bp_mini_directory_s *next;
    char *path;
    bp_uint64 mtime;
    bp_uint16 flags;
    bp_uint8 fat_valid;
    bp_uint8 fat_value;
} bp_mini_directory_t;

typedef struct {
    bp_mini_directory_t *head;
    unsigned count;
} bp_mini_directory_queue_t;

typedef int (*bp_mini_directory_apply_fn)(const bp_mini_directory_t *directory,
                                           void *user_data);

int bp_mini_directory_add(bp_mini_directory_queue_t *queue, const char *path,
                          const bp_mini_entry_t *entry);
int bp_mini_directory_set_fat(bp_mini_directory_queue_t *queue, const char *path,
                              bp_uint8 valid, bp_uint8 value);
int bp_mini_directory_finish(bp_mini_directory_queue_t *queue, int apply,
                             bp_mini_directory_apply_fn apply_fn, void *user_data);

/* Convert unsigned long n to decimal in buf[11]; returns pointer to first digit.
 * buf must be at least 11 bytes. */
char *bp_mini_ultoa(unsigned long n, char *buf);

/* Write at most len bytes of name to stdout.
 * Characters 0x20-0x7E are printed verbatim; all others become '?'. */
void print_utf8_safe(const char *name, unsigned int len);

/* Return a constant string for a BP_ERR_* code. */
const char *bp_mini_strerror(int code);

/* Consume encryption options before the platform's ordinary parsing. */
int bp_mini_crypto_options(int *argc, char **argv);
#ifdef BP_MINI_ENCRYPTION
void bp_mini_crypto_usage(void);
void bp_mini_crypto_clear(void);
#endif

/* Write a human-readable size (e.g. "4 KB", "1 MB") to buf[32].
 * buf must be at least 32 bytes. */
void format_size64_mini(bp_uint64 v, char *buf);

/* Parse a block size string ("8k", "16k", "32k").
 * Returns nonzero on success and writes the block size to *out.
 * Caps at BP_MINI_MAX_BLOCK_SIZE.  Returns 0 if unrecognised. */
int parse_block_size_mini(const char *s, bp_uint32 *out);

/* ---- Watcom-only helpers (DOS/Win16/OS2-16 builds) -------------------- */
#ifdef __WATCOMC__
#include <io.h>
#include <fcntl.h>
#include <dos.h>

/* The byte count of a 16-bit read() or write(): they return int, so a
 * transfer of 32 KiB or more reads as negative.  Only -1 is an error. */
#define BP_IO_COUNT(r) ((r) == -1 ? -1L : (long)(unsigned)(r))

/* Fill a bp_io_t from a Watcom file descriptor (from open()).
 * Uses read/write/lseek directly -- no stdio buffering. */
void bp_io_from_handle(bp_io_t *io, int fd);

/* Write a NUL-terminated string to file descriptor fd. */
void bp_wstr(int fd, const char *s);

/* Write unsigned long n as decimal digits to fd. */
void bp_wulong(int fd, unsigned long n);

/* Write unsigned int n right-aligned in a 3-character field (space-padded)
 * to fd.  n is clamped to 999. */
void bp_wuint3(int fd, unsigned int n);

/* Convert a DOS packed date/time to Unix epoch seconds (UTC approximation).
 * dos_date: bits 15-9 = year-1980, 8-5 = month, 4-0 = day.
 * dos_time: bits 15-11 = hours, 10-5 = minutes, 4-0 = seconds/2. */
unsigned long bp_dos_to_epoch(unsigned dos_date, unsigned dos_time);

/* Convert Unix epoch seconds to DOS packed date/time.
 * Clamps to DOS range 1980-01-01 .. 2107-12-31. */
void bp_epoch_to_dos(unsigned long epoch, unsigned *dos_date, unsigned *dos_time);

#endif /* __WATCOMC__ */

#endif /* BP_MINI_COMMON_H */
