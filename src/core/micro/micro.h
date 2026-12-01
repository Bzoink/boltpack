/*
 * micro.h -- BoltPack Micro reference reader and writer (EXPERIMENTAL).
 *
 * Micro is a small sequential archive for 8-bit machines (format_version
 * 0x0102; readers also accept 0x0101). The specification is
 * docs/micro-format-1.2.md. This code is strict C89, uses no malloc and no function pointers, and
 * is written to be correct where int is 16 bits.
 *
 * Files: micro_crc.c (CRC-16, names; both directions), micro_dec.c (BoltLite
 * decoder and mu_extract; extract-only programs), micro_enc.c (BoltLite
 * encoder and the writer; create-only programs). A program links only the
 * files it needs, so an extractor carries no encoder and a creator no decoder.
 *
 * The program that uses it supplies the I/O (the "port"): the functions
 * declared below as extern. The caller supplies the block buffers.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#ifndef MICRO_H
#define MICRO_H

typedef unsigned char  mu_u8;
typedef unsigned short mu_u16;   /* 16 bits or more; values are masked */
typedef unsigned long  mu_u32;   /* 32 bits or more; values are masked */

#define MU_FORMAT_VERSION_1 0x0101U
#define MU_FORMAT_VERSION   0x0102U
#define MU_MIN_CODE       9U
#define MU_MAX_CODE       13U
#define MU_NAME_MAX       63U

/* Largest block code this build can hold; buffers must be 1 << MU_BUF_CODE. */
#ifndef MU_BUF_CODE
#define MU_BUF_CODE       13U
#endif
#define MU_BUF_SIZE       (1U << MU_BUF_CODE)

#define MU_METHOD_STORED  0
#define MU_METHOD_LITE    1
#define MU_ENTRY_FILE     0
#define MU_ENTRY_DIR      1

#ifndef MU_READER_API
#define MU_READER_API
#endif

#ifndef MU_WRITER_API
#define MU_WRITER_API
#endif

/* Status codes (0 is success). */
#define MU_OK              0
#define MU_ERR_NOT_ARCHIVE (-1)   /* magic is not BOLT */
#define MU_ERR_VERSION     (-2)   /* unsupported Micro format_version */
#define MU_ERR_UNSUPPORTED (-3)   /* reserved bit, name_len >= 64, unknown method */
#define MU_ERR_CORRUPT     (-4)   /* header CRC, lengths, name, block data */
#define MU_ERR_CHECKSUM    (-5)   /* file CRC-16 mismatch */
#define MU_ERR_TRUNCATED   (-6)   /* input ended before the end marker */
#define MU_ERR_BLOCK_SIZE  (-7)   /* block size larger than this build's buffers */
#define MU_ERR_IO          (-8)   /* the port failed, or a source ended early */
#define MU_ERR_ARG         (-9)
#define MU_ERR_ABORTED     (-10)  /* the port answered MU_OUT_ABORT */

/* Answers of mu_out_begin. */
#define MU_OUT_EXTRACT     0
#define MU_OUT_SKIP        1      /* walk the blocks without decoding (listing) */
#define MU_OUT_ABORT       (-1)

#ifdef MU_HOST_IO
#define MU_ERR_METHOD      (-11)  /* distinguish an unknown method from reserved flags */

/* Host builds keep the stream and codec state with each operation. The end
 * callback is also made for entries walked without decoding, after their
 * block lengths are known. */
typedef struct {
    void *user;
    unsigned (*read)(void *user, mu_u8 *buf, unsigned n);
    int (*begin)(void *user, const mu_u8 *name, unsigned len, mu_u32 size, int method, int type);
    int (*write)(void *user, const mu_u8 *buf, unsigned n);
    void (*end)(void *user, int status, mu_u32 compressed);
    unsigned code;
    unsigned version;
} mu_reader_t;

typedef struct {
    void *user;
    int (*write)(void *user, const mu_u8 *buf, unsigned n);
    unsigned (*read)(void *user, mu_u8 *buf, unsigned n);
    unsigned (*compress)(void *user, const mu_u8 *buf, unsigned n, mu_u8 *out);
    unsigned code;
} mu_writer_t;

#define MU_READER_PARAM mu_reader_t *port,
#define MU_WRITER_PARAM mu_writer_t *port,
#else
#define MU_READER_PARAM
#define MU_WRITER_PARAM

/* ---- port supplied by the program: reading an archive ---- */

/* Read up to n bytes of the archive; return the number read (less than n only
 * at the end of the input or on an error). */
extern unsigned mu_in_read(mu_u8 *buf, unsigned n);

/* Called once per entry before its data. name is UTF-8, name_len 1..63.
 * Return MU_OUT_EXTRACT, MU_OUT_SKIP or MU_OUT_ABORT. The port maps the name
 * to its file system and must report names it cannot represent. */
extern int mu_out_begin(const mu_u8 *name, unsigned name_len, mu_u32 size, int method, int type);

/* Called with each decoded piece of an extracted entry; return 0 on success. */
extern int mu_out_write(const mu_u8 *buf, unsigned n);

/* Called after an extracted entry with MU_OK or an error status. On an error
 * the port should delete or loudly mark the file it wrote. */
extern void mu_out_end(int status);

/* ---- port supplied by the program: writing an archive ---- */

/* Write n bytes of the archive; return 0 on success. */
extern int mu_dst_write(const mu_u8 *buf, unsigned n);

/* Read up to n bytes of the current source file; return the number read. */
extern unsigned mu_src_read(mu_u8 *buf, unsigned n);
#endif

/* ---- CRC-16/XMODEM ---- */

/* Continue a CRC over n bytes; start with 0. */
MU_READER_API mu_u16 mu_crc16(mu_u16 crc, const mu_u8 *buf, unsigned n);

/* ---- names ---- */

/* 1 if name is valid as a flat Micro 1.1 name, else 0. */
MU_READER_API int mu_name_ok(const mu_u8 *name, unsigned len);
/* 1 if name is a canonical relative Micro 1.2 path, else 0. */
MU_READER_API int mu_path_ok(const mu_u8 *name, unsigned len);

/* ---- BoltLite codec (method 1), standalone ---- */

/* Decode exactly dst_len bytes from exactly src_len bytes; 0 on success,
 * MU_ERR_CORRUPT on malformed input. n <= 8192. */
MU_READER_API int mu_lite_decode(const mu_u8 *src, unsigned src_len, mu_u8 *dst, unsigned dst_len);

/* Compress n bytes (n <= 8192) into dst, which holds at least n bytes. Returns
 * the compressed length, or 0 when the result would not be smaller than n. */
unsigned mu_lite_encode(const mu_u8 *src, unsigned n, mu_u8 *dst);

/* ---- reading ---- */

/* Read a whole archive through the port. inbuf and outbuf each hold
 * MU_BUF_SIZE bytes. Returns MU_OK; or the first per-entry error (checksum,
 * unsupported method) after continuing past it; or a framing error at once. */
MU_READER_API int mu_extract(MU_READER_PARAM mu_u8 *inbuf, mu_u8 *outbuf);

/* ---- writing ---- */

/* Write the header for blocks of 1 << code bytes (code 9..13). */
MU_WRITER_API int mu_write_begin(MU_WRITER_PARAM unsigned code);

/* Write one file of exactly size bytes, read through mu_src_read. method 1
 * compresses; blocks that do not shrink are stored. inbuf and outbuf each hold
 * 1 << code bytes. */
MU_WRITER_API int mu_write_entry(MU_WRITER_PARAM const mu_u8 *name, unsigned name_len, mu_u32 size, int method,
                   mu_u8 *inbuf, mu_u8 *outbuf);

/* Write one empty directory record (Micro 1.2). */
MU_WRITER_API int mu_write_dir(MU_WRITER_PARAM const mu_u8 *name, unsigned name_len);

/* Write the end marker. */
#ifdef MU_HOST_IO
MU_WRITER_API int mu_write_end(mu_writer_t *port);
#else
MU_WRITER_API int mu_write_end(void);
#endif

#endif /* MICRO_H */
