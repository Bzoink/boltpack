/*
 * Format selection shared by Micro-capable frontends.
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#ifndef BP_FRONTEND_MICRO_CREATE_H
#define BP_FRONTEND_MICRO_CREATE_H

#ifndef __PLAN9__
#include <string.h>
#endif

static int bp_micro_output_path(const char *path)
{
    size_t n = strlen(path);
    if (n < 4U) return 0;
    path += n - 4U;
    return path[0] == '.' &&
           (path[1] == 'b' || path[1] == 'B') &&
           (path[2] == 'l' || path[2] == 'L') &&
           (path[3] == 'm' || path[3] == 'M');
}

static bp_uint8 bp_micro_gui_method(int method)
{
    return method == BP_METHOD_STORED ? BP_METHOD_STORED : BP_METHOD_BOLTLITE;
}

static bp_uint32 bp_micro_small_block_size(const char *s)
{
    if (strcmp(s, "512") == 0) return 512;
    if (strcmp(s, "1k") == 0 || strcmp(s, "1K") == 0) return 1024;
    if (strcmp(s, "2k") == 0 || strcmp(s, "2K") == 0) return 2048;
    if (strcmp(s, "4k") == 0 || strcmp(s, "4K") == 0) return 4096;
    return 0;
}

static const char *bp_micro_create_options(int micro, int incompatible,
                                            bp_uint32 block_size, int codec_given,
                                            bp_uint8 *method)
{
    if (micro) {
        if (incompatible)
            return "--micro requires create with one plain archive and no target profile";
        if (!codec_given) *method = BP_METHOD_BOLTLITE;
        if (*method != BP_METHOD_STORED && *method != BP_METHOD_BOLTLITE)
            return "Micro supports only Stored and BoltLite";
        if (block_size > BP_BLOCK_8K)
            return "Micro block size must be 512, 1k, 2k, 4k or 8k";
    } else if (block_size != 0 && block_size < BP_BLOCK_8K) {
        return "block sizes below 8 KiB are available with --micro";
    }
    return NULL;
}

#endif
