/*
 * BPMICRO -- standalone Micro archiver for DOS16 and CP/M-86.
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../core/archive_peek.h"
#include "../../core/micro/micro.h"

#ifdef BP_MICRO_CPM86
#include "../cpm86/cpm86_path.h"
#define PATH_CAPACITY BP_CPM86_NAME_SIZE
#else
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include "../../core/bp_codepage.h"
#include "../dos16/path83.h"
#define PATH_CAPACITY 260
#endif

#define LOCAL_NAME_SIZE 13

typedef struct name_node {
    struct name_node *next;
    char key[LOCAL_NAME_SIZE];
} name_node_t;

static mu_u8 input_block[MU_BUF_SIZE], output_block[MU_BUF_SIZE];
static FILE *archive, *source, *output;
static char output_path[PATH_CAPACITY];
static const char *destination;
static name_node_t *names;
static char mode;
static unsigned long dir_count;
static unsigned long file_count;
static int io_failed;

static int report(const char *message, const char *detail)
{
    if (detail != NULL) fprintf(stderr, "BPMICRO: %s: %s\n", message, detail);
    else fprintf(stderr, "BPMICRO: %s\n", message);
    return 1;
}

static const char *status_message(int status)
{
    switch (status) {
    case MU_ERR_NOT_ARCHIVE: return "unrecognized archive header";
    case MU_ERR_VERSION: return "unsupported Micro format version";
    case MU_ERR_TRUNCATED: return "archive is truncated";
    case MU_ERR_CHECKSUM: return "file CRC-16 mismatch";
    case MU_ERR_UNSUPPORTED: return "unsupported Micro feature";
    case MU_ERR_CORRUPT: return "archive is damaged";
    case MU_ERR_ARG: return "invalid Micro entry";
    default: return "archive I/O failed";
    }
}

static int archive_file_leaf(const char *path, char *local)
{
    const char *leaf = path;
    const char *p;
#ifndef BP_MICRO_CPM86
    char roundtrip[MU_NAME_MAX + 1U];
#endif
    for (p = path; *p != '\0'; p++)
        if (*p == '/' || *p == '\\' || *p == ':') leaf = p + 1;
#ifdef BP_MICRO_CPM86
    return bp_cpm86_project_name(leaf, local);
#else
    return bp_utf8_to_local(leaf, local, LOCAL_NAME_SIZE, BP_MINI_CODEPAGE) == 0 &&
           dos16_component_is_83(local, strlen(local)) &&
           bp_local_to_utf8(local, roundtrip, sizeof roundtrip, BP_MINI_CODEPAGE) == 0 &&
           strcmp(leaf, roundtrip) == 0;
#endif
}

static int file_leaf(const char *path, char *local)
{
#ifdef BP_MICRO_CPM86
    const char *leaf = path;
    const char *p;
    for (p = path; *p != '\0'; p++)
        if (*p == '/' || *p == '\\' || *p == ':') leaf = p + 1;
    return bp_cpm86_project_name(leaf, local);
#else
    const char *leaf = path;
    const char *p;
    if (strlen(path) >= PATH_CAPACITY || !dos16_path_is_83(path, BP_TYPE_DATA))
        return 0;
    for (p = path; *p != '\0'; p++)
        if (*p == '/' || *p == '\\' || *p == ':') leaf = p + 1;
    if (!dos16_component_is_83(leaf, strlen(leaf))) return 0;
    strcpy(local, leaf);
    return 1;
#endif
}

static int remember_name(const char *name)
{
    char key[LOCAL_NAME_SIZE];
    name_node_t *node;
#ifdef BP_MICRO_CPM86
    strcpy(key, name);  /* the CP/M projection already folds names to uppercase */
#else
    if (bp_local_casefold(name, key, sizeof key, BP_MINI_CODEPAGE) != 0)
        return report("cannot compare name", name);
#endif
    for (node = names; node != NULL; node = node->next) {
        if (strcmp(node->key, key) == 0)
            return report("duplicate destination name", name);
    }
    node = (name_node_t *)malloc(sizeof *node);
    if (node == NULL) return report("out of memory checking names", NULL);
    strcpy(node->key, key);
    node->next = names;
    names = node;
    return 0;
}

static void clear_names(void)
{
    while (names != NULL) {
        name_node_t *next = names->next;
        free(names);
        names = next;
    }
}

static int file_exists(const char *path)
{
#ifdef BP_MICRO_CPM86
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) return 0;
    fclose(fp);
#else
    struct stat status;
    if (stat(path, &status) != 0) return 0;
#endif
    return 1;
}

static FILE *open_new(const char *path)
{
    FILE *fp;
#ifndef BP_MICRO_CPM86
    int fd;
#endif

    if (file_exists(path)) {
        report("destination already exists", path);
        return NULL;
    }
#ifdef BP_MICRO_CPM86
    /* The CP/M-86 stdio runtime has no fdopen. */
    fp = fopen(path, "wb");
    if (fp == NULL) report("cannot create file", path);
#else
    fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_BINARY, 0);
    if (fd < 0) {
        report("cannot create file", path);
        return NULL;
    }
    fp = fdopen(fd, "wb");
    if (fp == NULL) {
        close(fd);
        remove(path);
        report("cannot open output stream", path);
    }
#endif
    return fp;
}

static int close_output(FILE *fp, const char *path, int status)
{
    if (fclose(fp) != 0 && status == MU_OK) status = MU_ERR_IO;
    if (status != MU_OK && remove(path) != 0) {
        report("cannot remove partial output", path);
    }
    return status;
}

static int output_name(const char *leaf)
{
    size_t len = destination != NULL ? strlen(destination) : 0;
    if (len + strlen(leaf) + 2U > sizeof output_path) return 0;
    if (len != 0) {
        memcpy(output_path, destination, len);
        if (destination[len - 1U] != '\\' && destination[len - 1U] != '/' &&
            destination[len - 1U] != ':')
            output_path[len++] = '\\';
    }
    strcpy(output_path + len, leaf);
    return 1;
}

/* The wire reader walks framing in preflight mode before opening any output. */
unsigned mu_in_read(mu_u8 *buf, unsigned n)
{
    unsigned got = (unsigned)fread(buf, 1, n, archive);
    if (ferror(archive)) io_failed = 1;
    return got;
}

int mu_out_begin(const mu_u8 *name, unsigned len, mu_u32 size, int method, int type)
{
    char utf8[MU_NAME_MAX + 1U];
    char leaf[LOCAL_NAME_SIZE];

    memcpy(utf8, name, len);
    utf8[len] = '\0';
    if (mode == 'l') {
        if (type == MU_ENTRY_DIR) printf("%10lu  %-8s %s/\n", 0UL, "Directory", utf8);
        else printf("%10lu  %-8s %s\n", size,
                    method == MU_METHOD_STORED ? "Stored" :
                    method == MU_METHOD_LITE ? "BoltLite" : "Unknown", utf8);
        return MU_OUT_SKIP;
    }
    if (mode == 'i') {
        if (type == MU_ENTRY_DIR) dir_count++;
        else file_count++;
        return MU_OUT_SKIP;
    }
    if (mode == 't') {
        printf("Testing %s\n", utf8);
        return MU_OUT_EXTRACT;
    }
    if (type == MU_ENTRY_DIR) {
        printf("Skipped directory (this BPMICRO build extracts files into one directory): %s\n", utf8);
        return MU_OUT_SKIP;
    }
    if (!archive_file_leaf(utf8, leaf) || !output_name(leaf)) {
        report("cannot represent this path as a local 8.3 file", utf8);
        return MU_OUT_ABORT;
    }
    if (mode == 'p') {
        if (method != MU_METHOD_STORED && method != MU_METHOD_LITE) {
            report("unsupported compression method", utf8);
            return MU_OUT_ABORT;
        }
        if (remember_name(leaf) != 0) return MU_OUT_ABORT;
        if (file_exists(output_path)) {
            report("destination already exists", output_path);
            return MU_OUT_ABORT;
        }
        return MU_OUT_SKIP;
    }
    output = open_new(output_path);
    return output != NULL ? MU_OUT_EXTRACT : MU_OUT_ABORT;
}

int mu_out_write(const mu_u8 *buf, unsigned n)
{
    return mode == 't' ? 0 : fwrite(buf, 1, n, output) != n;
}

void mu_out_end(int status)
{
    if (output == NULL) return;
    if (close_output(output, output_path, status) != MU_OK) io_failed = 1;
    else printf("Extracted %s\n", output_path);
    output = NULL;
}

static int handoff_standard(const char *path, int version)
{
    fprintf(stderr, "Standard BoltPack archive. Use %sBPMINI",
            version == 8 ? "encryption-enabled " : "");
    if (mode == 'c') fputs(" to open it.\n", stderr);
    else fprintf(stderr, " %c %s.\n", toupper((unsigned char)mode), path);
    return 1;
}

static int read_archive(const char *path)
{
    bp_uint8 header[7];
    size_t got;
    int version, status;

    archive = fopen(path, "rb");
    if (archive == NULL) return report("cannot open archive", path);
    got = fread(header, 1, sizeof header, archive);
    version = got >= 6U ? bp_header_format_version(header) : 0;
    if (version == BP_FORMAT7_VERSION || version == 8) {
        fclose(archive);
        return handoff_standard(path, version);
    }
    if (ferror(archive) || fseek(archive, 0L, SEEK_SET) != 0) {
        fclose(archive);
        return report("cannot read archive", path);
    }

    status = MU_OK;
    dir_count = 0UL;
    file_count = 0UL;
    if (mode == 'x') {
        mode = 'p';
        status = mu_extract(input_block, output_block);
        clear_names();
        if (status == MU_OK && (io_failed || fseek(archive, 0L, SEEK_SET) != 0))
            status = MU_ERR_IO;
        mode = 'x';
    }
    if (status == MU_OK) status = mu_extract(input_block, output_block);
    if (fclose(archive) != 0) io_failed = 1;
    if (status == MU_OK && io_failed) status = MU_ERR_IO;
    if (status == MU_ERR_ABORTED) return 1; /* the callback reported the name */
    if (status != MU_OK) return report(status_message(status), path);
    if (mode == 'i') {
        if (got != sizeof header || header[6] < MU_MIN_CODE || header[6] > MU_MAX_CODE)
            return report("invalid Micro header", path);
        printf("Format: Micro 1.%u (0x%04X)\nBlock size: %u\nFiles: %lu\nDirectories: %lu\n",
               (unsigned)header[4], (unsigned)bp_header_format_version(header),
               1U << header[6], file_count, dir_count);
    }
    return 0;
}

int mu_dst_write(const mu_u8 *buf, unsigned n)
{
    return fwrite(buf, 1, n, archive) != n;
}

unsigned mu_src_read(mu_u8 *buf, unsigned n)
{
    unsigned got = (unsigned)fread(buf, 1, n, source);
    if (ferror(source)) io_failed = 1;
    return got;
}

/* Return the exact size seen by the target's binary file API. */
static long source_size(const char *path)
{
    long size;
#ifndef BP_MICRO_CPM86
    struct stat status;
    if (stat(path, &status) != 0 || !S_ISREG(status.st_mode)) return -1;
#endif
    source = fopen(path, "rb");
    if (source == NULL) return -1;
    if (fseek(source, 0L, SEEK_END) != 0 || (size = ftell(source)) < 0 ||
        fseek(source, 0L, SEEK_SET) != 0) {
        fclose(source);
        return -1;
    }
    return size;
}

static int create_archive(const char *path, int argc, char **argv, int method)
{
    char leaf[LOCAL_NAME_SIZE];
    char utf8[MU_NAME_MAX + 1U];
    int i, status;

    if (!file_leaf(path, leaf)) return report("invalid archive path", path);
    if (file_exists(path)) {
        bp_uint8 header[6];
        FILE *old = fopen(path, "rb");
        if (old != NULL) {
            size_t got = fread(header, 1, sizeof header, old);
            int version = got == sizeof header ? bp_header_format_version(header) : 0;
            fclose(old);
            if (version == BP_FORMAT7_VERSION || version == 8)
                return handoff_standard(path, version);
        }
        return report("destination already exists", path);
    }
    for (i = 0; i < argc; i++) {
        if (!file_leaf(argv[i], leaf)) {
            clear_names();
            return report("invalid source path", argv[i]);
        }
        if (remember_name(leaf) != 0) {
            clear_names();
            return 1;
        }
        if (source_size(argv[i]) < 0) {
            clear_names();
            return report("cannot size source file", argv[i]);
        }
        if (fclose(source) != 0) {
            clear_names();
            return report("cannot close source file", argv[i]);
        }
    }
    clear_names();
    archive = open_new(path);
    if (archive == NULL) return 1;
    status = mu_write_begin(MU_BUF_CODE);
    for (i = 0; i < argc && status == MU_OK; i++) {
        long size;
        if (!file_leaf(argv[i], leaf)) {
            status = MU_ERR_ARG;
            break;
        }
#ifdef BP_MICRO_CPM86
        strcpy(utf8, leaf);
#else
        if (bp_local_to_utf8(leaf, utf8, sizeof utf8, BP_MINI_CODEPAGE) != 0) {
            status = MU_ERR_ARG;
            break;
        }
#endif
        size = source_size(argv[i]);
        if (size < 0) {
            status = MU_ERR_IO;
            break;
        }
        status = mu_write_entry((const mu_u8 *)utf8, (unsigned)strlen(utf8),
                                (mu_u32)size, method, input_block, output_block);
        if ((fclose(source) != 0 || io_failed) && status == MU_OK) status = MU_ERR_IO;
    }
    if (status == MU_OK) status = mu_write_end();
    status = close_output(archive, path, status);
    if (status != MU_OK) return report(status_message(status), path);
    return 0;
}

int main(int argc, char **argv)
{
    char leaf[LOCAL_NAME_SIZE];

    if (argc >= 3 && strlen(argv[1]) == 1) {
        mode = (char)tolower((unsigned char)argv[1][0]);
        if (mode == 'c') {
            int arg = 2;
            int method = MU_METHOD_STORED;
            const char *option = argv[arg];

            if (strlen(option) == 3 && option[0] == '-' &&
                tolower((unsigned char)option[1]) == 'm') {
                if (option[2] == '1') method = MU_METHOD_LITE;
                else if (option[2] != '0') return report("use -m0 or -m1", option);
                arg++;
            }
            if (argc > arg + 1)
                return create_archive(argv[arg], argc - arg - 1, argv + arg + 1, method);
        }
#ifndef BP_MICRO_CPM86
        if (mode == 'x' && argc == 4) {
            struct stat status;
            destination = argv[3];
            if (strlen(destination) >= PATH_CAPACITY ||
                !dos16_path_is_83(destination, BP_TYPE_DIR) ||
                stat(destination, &status) != 0 || !S_ISDIR(status.st_mode))
                return report("destination must be an existing DOS directory", destination);
            argc--;
        }
#endif
        if (argc == 3 && (mode == 'i' || mode == 'l' || mode == 't' || mode == 'x')) {
            if (!file_leaf(argv[2], leaf)) return report("invalid archive path", argv[2]);
            return read_archive(argv[2]);
        }
    }
    fputs("Usage: BPMICRO C [-m0|-m1] archive file...\n"
          "       BPMICRO L|T|I archive\n"
#ifdef BP_MICRO_CPM86
          "       BPMICRO X archive\n"
#else
          "       BPMICRO X archive [directory]\n"
#endif
          "-m0 stores files (default). -m1 compresses with BoltLite.\n", stderr);
    return 2;
}
