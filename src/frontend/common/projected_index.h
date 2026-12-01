/* Projected paths shared by Mini extraction and host-side destination checks.
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#ifndef BP_PROJECTED_INDEX_H
#define BP_PROJECTED_INDEX_H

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

#endif

#ifdef BP_PROJECTED_INDEX_IMPLEMENTATION
#include <stdlib.h>
#include <string.h>
#include "../../core/bp_codepage.h"

static int bp_projected_index_init(bp_mini_projected_index_t *index)
{
    size_t meta_size;
    unsigned char *meta;
    if (index == NULL) return BP_ERR_INVALID_ARG;
    memset(index, 0, sizeof(*index));
    meta_size = (size_t)BP_MINI_PROJECTED_INDEX_MAX *
                (sizeof(unsigned short) * 2U + sizeof(unsigned char));
    index->allocation = (char *)malloc(meta_size + BP_MINI_PROJECTED_INDEX_BYTES);
    if (index->allocation == NULL) return BP_ERR_NOMEM;
    meta = (unsigned char *)index->allocation;
    index->exact_offset = (unsigned short *)meta;
    meta += sizeof(unsigned short) * BP_MINI_PROJECTED_INDEX_MAX;
    index->folded_offset = (unsigned short *)meta;
    meta += sizeof(unsigned short) * BP_MINI_PROJECTED_INDEX_MAX;
    index->is_directory = meta;
    meta += sizeof(unsigned char) * BP_MINI_PROJECTED_INDEX_MAX;
    index->storage = (char *)meta;
    return BP_OK;
}

static void bp_projected_index_free(bp_mini_projected_index_t *index)
{
    if (index == NULL) return;
    free(index->allocation);
    memset(index, 0, sizeof(*index));
}

static int mini_projected_index_add_key(bp_mini_projected_index_t *index,
                                        const char *exact,
                                        const char *folded,
                                        int is_directory)
{
    size_t length = strlen(exact);
    unsigned i;
    unsigned needed;
    if (length != strlen(folded)) return BP_ERR_INVALID_ARG;
    for (i = 0; i < index->count; i++) {
        const char *old_exact = index->storage + index->exact_offset[i];
        const char *old_folded = index->storage + index->folded_offset[i];
        if (strcmp(old_folded, folded) == 0) {
            if (strcmp(old_exact, exact) != 0 ||
                index->is_directory[i] != (unsigned char)(is_directory != 0) ||
                !is_directory)
                return BP_ERR_PARTIAL;
            return BP_OK;
        }
    }
    if (index->count >= BP_MINI_PROJECTED_INDEX_MAX)
        return BP_ERR_PARTIAL;
    needed = (unsigned)(length + 1U) * 2U;
    if (needed > BP_MINI_PROJECTED_INDEX_BYTES - index->used)
        return BP_ERR_PARTIAL;
    index->exact_offset[index->count] = (unsigned short)index->used;
    memcpy(index->storage + index->used, exact, length + 1U);
    index->used += (unsigned)(length + 1U);
    index->folded_offset[index->count] = (unsigned short)index->used;
    memcpy(index->storage + index->used, folded, length + 1U);
    index->used += (unsigned)(length + 1U);
    index->is_directory[index->count] = (unsigned char)(is_directory != 0);
    index->count++;
    return BP_OK;
}

static int bp_projected_index_add(bp_mini_projected_index_t *index,
                                const char *local_path, int is_directory,
                                  int codepage)
{
    char *scratch;
    char *exact;
    char *folded;
    size_t length, i;
    unsigned saved_count, saved_used;
    int rc = BP_OK;
    if (index == NULL || index->storage == NULL || local_path == NULL)
        return BP_ERR_INVALID_ARG;
    length = strlen(local_path);
    if (length == 0 || length >= 260U) return BP_ERR_NAME_TOO_LONG;
    scratch = (char *)malloc(520U);
    if (scratch == NULL) return BP_ERR_NOMEM;
    exact = scratch;
    folded = scratch + 260U;
    memcpy(exact, local_path, length + 1U);
    for (i = 0; i < length; i++) if (exact[i] == '/') exact[i] = '\\';
    while (length != 0 && exact[length - 1U] == '\\') length--;
    if (length == 0) {
        free(scratch);
        return BP_ERR_INVALID_ARG;
    }
    exact[length] = '\0';
    saved_count = index->count;
    saved_used = index->used;

    for (i = 0; i <= length; i++) {
        int final_component = i == length;
        if (!final_component && exact[i] != '\\') continue;
        if (i == 0 || exact[i - 1U] == '\\') {
            rc = BP_ERR_INVALID_ARG;
            break;
        }
        {
            char saved = exact[i];
            exact[i] = '\0';
            rc = bp_local_casefold(exact, folded, 260,
                                   codepage);
            if (rc == 0)
                rc = mini_projected_index_add_key(index, exact, folded,
                                                   !final_component || is_directory);
            exact[i] = saved;
        }
        if (rc != BP_OK) break;
    }
    if (rc != BP_OK) {
        index->count = saved_count;
        index->used = saved_used;
        rc = rc == BP_CP_UNREPRESENTABLE ? BP_ERR_PARTIAL : rc;
    }
    free(scratch);
    return rc;
}
#endif
