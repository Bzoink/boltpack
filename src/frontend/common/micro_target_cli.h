/* Command line options shared by the Micro target profiles.
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#ifndef BP_MICRO_TARGET_CLI_H
#define BP_MICRO_TARGET_CLI_H

#include "micro_create.h"
#include "micro_target.h"

#define BP_MICRO_TARGET_HELP \
    "  c64                         Micro, flat Commodore names, up to 8 KiB blocks\n" \
    "  cpm80                       Micro, flat CP/M 8.3, up to 8 KiB blocks\n" \
    "  apple2                      Micro, ProDOS paths, up to 4 KiB blocks\n" \
    "  atari800                    Micro, flat Atari DOS 8.3, up to 8 KiB blocks\n" \
    "Micro profiles are for create and default to BoltLite level 2. Use -0 for Stored.\n"

static const char *bp_micro_target_options(target_profile_t profile, int micro,
                                           int incompatible, bp_uint32 *block_size,
                                           int codec_given, bp_uint8 *method,
                                           int *level)
{
    bp_uint32 limit = bp_micro_target_block_size(profile);
    const char *error = bp_micro_create_options(micro, incompatible, *block_size,
                                               codec_given, method);
    if (error || !micro) return error;
    if (limit) {
        if (*block_size > limit)
            return "Apple II Micro archives require blocks of 4 KiB or smaller";
        if (*block_size == 0) *block_size = limit;
    }
    if (*method == BP_METHOD_BOLTLITE) {
        if (*level > 2) return "BoltLite level must be 1-2";
        if (*level < 0) *level = *level == -3 ? 2 : 1;
        if (limit && *level == 0) *level = BP_MICRO_TARGET_BOLTLITE_LEVEL;
    } else if (*level != 0) {
        return "Micro compression levels are only supported with BoltLite";
    }
    return NULL;
}

#endif
