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

static int bp_micro_target_letter(unsigned char c)
{
    return c >= 'A' && c <= 'Z';
}

static int bp_micro_target_alnum(unsigned char c)
{
    return bp_micro_target_letter(c) || (c >= '0' && c <= '9');
}

/* The caller has already checked the general Micro path rules and folded
 * ASCII case for comparison. ProDOS is the only hierarchical destination. */
static int bp_micro_target_name_ok(target_profile_t profile, const char *name,
                                   int is_directory)
{
    const char *p;
    size_t length = strlen(name), part = 0;
    if (profile == TARGET_PROFILE_APPLE2) {
        for (p = name; *p; p++) {
            if (*p == '/') {
                part = 0;
            } else {
                if ((part == 0 && !bp_micro_target_letter(*p)) ||
                    (!bp_micro_target_alnum(*p) && *p != '.') || ++part > 15U)
                    return 0;
            }
        }
        return 1;
    }
    if (is_directory || strchr(name, '/')) return 0;
    if (profile == TARGET_PROFILE_C64) {
        for (p = name; *p; p++)
            if (!bp_micro_target_alnum(*p) && *p != '.' && *p != '-' && *p != '_')
                return 0;
        return length <= 16U;
    }

    p = strchr(name, '.');
    part = p ? (size_t)(p - name) : length;
    if (part == 0 || part > 8U || (p && (length - part > 4U || length - part == 1U)))
        return 0;
    if (profile == TARGET_PROFILE_ATARI800 && !bp_micro_target_letter(*name))
        return 0;
    for (p = name; *p; p++) {
        if (*p == '.' && (size_t)(p - name) == part) continue;
        if (!bp_micro_target_alnum(*p) &&
            (profile != TARGET_PROFILE_CPM80 || strchr("!#$%&'()-@^_{}~", *p) == NULL))
            return 0;
    }
    return 1;
}

/* Write the destination's ASCII comparison key without changing the source. */
static void bp_micro_target_fold(char *key, const char *name)
{
    while (*name != '\0') {
        unsigned char c = (unsigned char)*name++;
        *key++ = (char)(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
    }
    *key = '\0';
}

#endif
