/* Destination settings for the 8-bit BoltPack Micro builds.
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#ifndef BP_MICRO_TARGET_H
#define BP_MICRO_TARGET_H

#include "target_profiles.h"

#define BP_MICRO_TARGET_BOLTLITE_LEVEL 2

/* Zero identifies options without a specific Micro destination. */
static bp_uint32 bp_micro_target_block_size(target_profile_t profile)
{
    switch (profile) {
    case TARGET_PROFILE_APPLE2: return 4096;
    case TARGET_PROFILE_C64:
    case TARGET_PROFILE_CPM80:
    case TARGET_PROFILE_ATARI800: return BP_BLOCK_8K;
    default: return 0;
    }
}

#endif
