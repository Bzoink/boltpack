/* Validate the archive paths collected by a frontend before packing files.
 * Include after the frontend's add_job_list_t definition.
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#ifndef BP_MICRO_TARGET_JOBS_H
#define BP_MICRO_TARGET_JOBS_H

#include "micro_target.h"
#include "../posix/archive_preflight.h"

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

/* bad_name points into the job list for a per-entry diagnostic. */
static int bp_micro_target_preflight(add_job_list_t *jobs, target_profile_t profile,
                                     const char **bad_name)
{
    bp_posix_preflight_t names;
    int i, rc = BP_OK;
    *bad_name = NULL;
    if (jobs->count == 0) return BP_ERR_INVALID_ARG;
    memset(&names, 0, sizeof names);
    for (i = 0; i < jobs->count; i++) {
        add_job_t *job = &jobs->items[i];
        char upper[64]; /* Micro paths are limited to 63 bytes. */
        size_t j, length = strlen(job->arcname);
        int is_directory = job->entry_type == BP_TYPE_DIR;
        if (is_directory && length && job->arcname[length - 1] == '/')
            job->arcname[--length] = '\0';
        if ((job->entry_type != BP_TYPE_DATA && !is_directory) ||
            !bp_micro_name_is_valid(job->arcname)) {
            *bad_name = job->arcname;
            rc = BP_ERR_INVALID_ARG;
            break;
        }
        for (j = 0; j < length; j++) {
            unsigned char c = (unsigned char)job->arcname[j];
            upper[j] = (char)(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
        }
        upper[length] = '\0';
        if (!bp_micro_target_name_ok(profile, upper, is_directory)) {
            *bad_name = job->arcname;
            rc = BP_ERR_INVALID_ARG;
            break;
        }
        rc = bp_posix_preflight_add(&names, upper, length, is_directory);
        if (rc != BP_OK) break;
        if (profile == TARGET_PROFILE_APPLE2 || profile == TARGET_PROFILE_ATARI800)
            memcpy(job->arcname, upper, length);
    }
    if (rc == BP_OK) rc = bp_posix_preflight_finish(&names);
    bp_posix_preflight_free(&names);
    return rc;
}

#endif
