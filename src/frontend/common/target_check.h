/* Read-only checks against existing BoltPack destination profiles.
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#ifndef BP_TARGET_CHECK_H
#define BP_TARGET_CHECK_H

#include <stdio.h>
#include "../../core/archiver.h"
#include "../../core/compress.h"
#include "micro_target.h"
#include "../posix/archive_preflight.h"
#include "../dos16/path83.h"
#include "../cpm86/cpm86_path.h"

#define BP_PROJECTED_INDEX_IMPLEMENTATION
#include "projected_index.h"
#undef BP_PROJECTED_INDEX_IMPLEMENTATION

static const struct {
    target_profile_t profile;
    const char *id;
    const char *label;
} bp_target_check_profiles[] = {
    { TARGET_PROFILE_C64, "c64", "Commodore 64" },
    { TARGET_PROFILE_CPM80, "cpm80", "CP/M-80" },
    { TARGET_PROFILE_APPLE2, "apple2", "Apple II ProDOS" },
    { TARGET_PROFILE_ATARI800, "atari800", "Atari 800 DOS" },
    { TARGET_PROFILE_DOS16_CP850_MINI, "dos16-cp850-mini", "DOS16 Mini (CP850)" },
    { TARGET_PROFILE_CPM86_83, "cpm86-83", "CP/M-86 Mini" }
};
#define BP_TARGET_CHECK_COUNT (sizeof(bp_target_check_profiles) / sizeof(bp_target_check_profiles[0]))
#define BP_TARGET_CHECK_MAX_DIAGNOSTICS 40U
#define BP_TARGET_CHECK_CPM86_MAX_ENTRIES 256U

typedef void (*bp_target_check_report_fn)(const char *message, void *user);

typedef struct {
    bp_uint32 entries;
    unsigned volumes;
    unsigned long issues;
} bp_target_check_result_t;

typedef struct {
    target_profile_t profile;
    bp_posix_preflight_t names;
    bp_mini_projected_index_t dos_names;
    bp_target_check_result_t *result;
    bp_target_check_report_fn report;
    void *user;
    int error;
} bp_target_check_t;

static void bp_target_check_issue(bp_target_check_t *check, const char *message,
                                  const char *name)
{
    char line[512];
    size_t i, n;
    check->result->issues++;
    if (check->report == NULL) return;
    if (check->result->issues == BP_TARGET_CHECK_MAX_DIAGNOSTICS + 1U)
        check->report("Further issues omitted.", check->user);
    if (check->result->issues > BP_TARGET_CHECK_MAX_DIAGNOSTICS) return;
    if (name == NULL) {
        check->report(message, check->user);
        return;
    }

    /* Archive names can contain terminal control characters. Keep each
     * diagnostic single-line, even for an archive from an untrusted source. */
    n = strlen(message);
    memcpy(line, message, n);
    line[n++] = ':';
    line[n++] = ' ';
    for (i = 0; name[i] != '\0' && n + 4U < sizeof(line); i++) {
        unsigned char c = (unsigned char)name[i];
        line[n++] = (char)(c < 0x20U || c == 0x7fU ? '?' : c);
    }
    if (name[i] != '\0') {
        memcpy(line + n, "...", 3);
        n += 3;
    }
    line[n] = '\0';
    check->report(line, check->user);
}

static int bp_target_check_dos_name(bp_mini_projected_index_t *index,
                                    const bp_entry_t *entry)
{
    char local[260], roundtrip[780];
    if (bp_utf8_to_local(entry->name, local, sizeof(local), BP_CP_850) != 0 ||
        bp_local_to_utf8(local, roundtrip, sizeof(roundtrip), BP_CP_850) != 0 ||
        strcmp(entry->name, roundtrip) != 0 ||
        !dos16_path_is_83(local, entry->entry_type))
        return BP_ERR_PARTIAL;
    return bp_projected_index_add(index, local, entry->entry_type == BP_TYPE_DIR,
                                  BP_CP_850);
}

/* BPMX creates folders as it encounters directory records. An earlier
 * descendant directory also creates its ancestors. */
static int bp_target_check_apple_parent(const bp_posix_preflight_t *names,
                                         const char *path)
{
    const char *slash = strrchr(path, '/');
    unsigned i;
    size_t len;
    if (slash == NULL) return 1;
    len = (size_t)(slash - path);
    for (i = names->count; i != 0; i--) {
        const bp_posix_projected_name_t *parent = &names->names[i - 1U];
        if (parent->is_directory && strncmp(parent->name, path, len) == 0 &&
            (parent->name[len] == '\0' || parent->name[len] == '/'))
            return 1;
    }
    return 0;
}

static void bp_target_check_entry(const bp_entry_t *entry, int status, void *user)
{
    bp_target_check_t *check = (bp_target_check_t *)user;
    int is_directory = entry->entry_type == BP_TYPE_DIR;
    int rc = BP_OK;
    char key[64];

    check->result->entries++;
    if (status == BP_ERR_UNSUPPORTED_METHOD ||
        (entry->method != BP_METHOD_STORED && entry->method != BP_METHOD_BOLTLITE))
        bp_target_check_issue(check, "Compression must be Stored or BoltLite", entry->name);
    if (bp_micro_target_block_size(check->profile) != 0) {
        if (entry->name_len >= sizeof(key)) {
            bp_target_check_issue(check, "Path exceeds the Micro name limit", entry->name);
            return;
        }
        bp_micro_target_fold(key, entry->name);
        if (!bp_micro_target_name_ok(check->profile, key, is_directory)) {
            bp_target_check_issue(check, "Name or directory is outside the destination profile", entry->name);
            return;
        }
        if ((check->profile == TARGET_PROFILE_APPLE2 ||
             check->profile == TARGET_PROFILE_ATARI800) &&
            strcmp(key, entry->name) != 0)
            bp_target_check_issue(check, "Destination profile uses uppercase names", entry->name);
        if (!is_directory && check->profile == TARGET_PROFILE_APPLE2 &&
            !bp_target_check_apple_parent(&check->names, key))
            bp_target_check_issue(check, "ProDOS parent directory must appear first", entry->name);
        rc = bp_posix_preflight_add(&check->names, key, strlen(key), is_directory);
    } else {
        if (entry->block_size > BP_BLOCK_32K)
            bp_target_check_issue(check, "Block size exceeds the 32 KiB Mini limit", entry->name);
        if (entry->original_size.hi != 0 || entry->original_size.lo > BP_PROFILE1_MAX_ARCHIVE)
            bp_target_check_issue(check, "Entry exceeds the signed 32-bit file size limit", entry->name);
        if (check->profile == TARGET_PROFILE_CPM86_83) {
            char projected[BP_CPM86_NAME_SIZE];
            if (entry->entry_type != BP_TYPE_DATA) {
                bp_target_check_issue(check, "CP/M-86 Mini restores regular files only", entry->name);
                return;
            }
            if (entry->flags != 0 || !bp_u64_is_zero(entry->mtime))
                bp_target_check_issue(check, "CP/M-86 Mini cannot restore these attributes", entry->name);
            if (!bp_cpm86_project_name(entry->name, projected) ||
                strcmp(entry->name, projected) != 0)
                bp_target_check_issue(check, "Expected a flat uppercase CP/M-86 8.3 name", entry->name);
        } else if (entry->entry_type == BP_TYPE_DATA || is_directory) {
            rc = bp_target_check_dos_name(&check->dos_names, entry);
        } else if (entry->entry_type != BP_TYPE_META ||
                   (entry->platform != BP_META_PORTABLE && entry->platform != BP_OS_DOS)) {
            bp_target_check_issue(check, "DOS16 Mini cannot restore this entry type or metadata", entry->name);
        }
    }
    if (rc == BP_ERR_NOMEM)
        check->error = rc;
    else if (rc != BP_OK)
        bp_target_check_issue(check, "Unrepresentable name, destination collision or name index limit", entry->name);
}

typedef struct {
    const bp_volume_source_t *source;
    int oversized;
} bp_target_check_volumes_t;

static bp_io_t *bp_target_check_open(void *user, bp_uint16 number, int reason)
{
    bp_target_check_volumes_t *volumes = (bp_target_check_volumes_t *)user;
    bp_io_t *io = volumes->source->open(volumes->source->user, number, reason);
    if (io == NULL) return NULL;
    if (io->seek(io->handle, 0, SEEK_END) == 0 &&
        io->tell(io->handle) > (bp_off_t)BP_PROFILE1_MAX_ARCHIVE) {
        volumes->oversized = 1;
        volumes->source->close(volumes->source->user, io);
        return NULL;
    }
    if (io->seek(io->handle, 0, SEEK_SET) != 0) {
        volumes->source->close(volumes->source->user, io);
        return NULL;
    }
    return io;
}

static void bp_target_check_close(void *user, bp_io_t *io)
{
    bp_target_check_volumes_t *volumes = (bp_target_check_volumes_t *)user;
    volumes->source->close(volumes->source->user, io);
}

/* BP_OK with issues means the archive falls outside the destination profile.
 * I/O, truncation and integrity failures take precedence over that verdict. */
static int bp_target_check_archive(const bp_volume_source_t *source,
                                   target_profile_t profile, bp_target_check_result_t *result,
                                   bp_target_check_report_fn report, void *user,
                                   bp_progress_fn progress, void *progress_user)
{
    bp_target_check_t check;
    bp_uint8 header[8];
    bp_io_t *file;
    long got;
    unsigned version;
    bp_uint32 micro_limit = bp_micro_target_block_size(profile);
    bp_volume_source_t bounded;
    bp_target_check_volumes_t volumes;
    bp_archive_info_t info;
    int rc;

    memset(result, 0, sizeof(*result));
    memset(&check, 0, sizeof(check));
    check.profile = profile;
    check.result = result;
    check.report = report;
    check.user = user;
    file = source->open(source->user, BP_VOLUME_LAST_REQUEST, BP_OK);
    if (file == NULL) return BP_ERR_VOLUME;
    got = file->read(file->handle, header, sizeof(header));
    source->close(source->user, file);
    if (got < 0) return BP_ERR_IO;
    if (got != (long)sizeof(header)) return BP_ERR_TRUNCATED;
    if (memcmp(header, "BOLT", 4) != 0) return BP_ERR_MAGIC;
    version = bp_read_le16(header + 4);

    if (micro_limit != 0 && !BP_FORMAT_IS_MICRO(version)) {
        bp_target_check_issue(&check, "This destination requires a Micro archive (.blm)", NULL);
        return BP_OK;
    }
    if (micro_limit == 0 && version != BP_FORMAT7_VERSION) {
        bp_target_check_issue(&check, "This profile requires a standard format 7 Mini archive", NULL);
        return BP_OK;
    }

    if (micro_limit != 0) {
        result->volumes = 1;
        if (header[6] >= 9U && header[6] <= 13U &&
            (1UL << header[6]) > micro_limit) {
            char message[100];
            sprintf(message, "Micro uses %u KiB blocks; destination accepts up to %lu KiB",
                    (unsigned)((1UL << header[6]) / 1024U), (unsigned long)(micro_limit / 1024U));
            bp_target_check_issue(&check, message, NULL);
        }
    } else {
        volumes.source = source;
        volumes.oversized = 0;
        bounded.user = &volumes;
        bounded.open = bp_target_check_open;
        bounded.close = bp_target_check_close;
        source = &bounded;
        rc = bp_archive_info_volumes(source, &info, NULL);
        if (volumes.oversized) {
            bp_target_check_issue(&check, "A volume exceeds the signed 32-bit Mini size limit", NULL);
            return BP_OK;
        }
        if (rc != BP_OK) return rc;
        result->volumes = info.volume_count;
        if (profile == TARGET_PROFILE_CPM86_83 && info.volume_count != 1U)
            bp_target_check_issue(&check, "CP/M-86 Mini requires a single volume", NULL);
        if (info.entry_count > (profile == TARGET_PROFILE_CPM86_83 ?
                               BP_TARGET_CHECK_CPM86_MAX_ENTRIES :
                               BP_PROFILE1_MAX_ENTRIES))
            bp_target_check_issue(&check, "Archive exceeds the destination entry limit", NULL);
    }

    if (profile == TARGET_PROFILE_DOS16_CP850_MINI) {
        rc = bp_projected_index_init(&check.dos_names);
        if (rc != BP_OK) return rc;
    }
    rc = bp_compress_init();
    if (rc == BP_OK)
        rc = bp_archive_test_volumes(source, bp_target_check_entry, &check, progress, progress_user);
    if (micro_limit == 0 && volumes.oversized) {
        bp_target_check_issue(&check, "A volume exceeds the signed 32-bit Mini size limit", NULL);
        rc = BP_OK;
    }
    if (rc == BP_OK && check.error != BP_OK) rc = check.error;
    if (rc == BP_OK && micro_limit != 0) {
        const char *conflict;
        rc = bp_posix_preflight_finish_ex(&check.names, &conflict);
        if (rc == BP_ERR_PARTIAL) {
            bp_target_check_issue(&check, "Destination has a case-folded name or file/directory collision", conflict);
            rc = BP_OK;
        }
    }
    bp_projected_index_free(&check.dos_names);
    bp_posix_preflight_free(&check.names);
    return rc;
}

#endif
