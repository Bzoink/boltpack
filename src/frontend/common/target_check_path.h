/* Shared presentation and file source for the CLI and FLTK destination check.
 * Include after the frontend's volume adapter and bp_strerror().
 */
#ifndef BP_TARGET_CHECK_PATH_H
#define BP_TARGET_CHECK_PATH_H

#include "target_check.h"

enum {
    BP_TARGET_CHECK_COMPATIBLE = 0,
    BP_TARGET_CHECK_INCOMPATIBLE = 1,
    BP_TARGET_CHECK_FAILED = 2,
    BP_TARGET_CHECK_CANCELLED = 3
};

static int bp_target_check_path(const char *archive, size_t target,
                                bp_target_check_report_fn report, void *user,
                                bp_progress_fn progress, void *progress_user)
{
    bp_vol_files_t *files = (bp_vol_files_t *)malloc(sizeof(*files));
    bp_volume_source_t source;
    bp_target_check_result_t result;
    char summary[160];
    int rc, selected = -1;

    if (files == NULL) {
        report("Destination check failed: out of memory", user);
        return BP_TARGET_CHECK_FAILED;
    }
    if (vol_files_init(files, archive) != 0) {
        free(files);
        report("Destination check failed: invalid or too long archive name", user);
        return BP_TARGET_CHECK_FAILED;
    }

    /* A destination check runs without asking to change media. */
    source.user = files;
    source.open = vol_src_open;
    source.close = vol_src_close;
    if (!files->last_given) {
        bp_io_t *file;
        selected = atoi(vol_ext_dot(archive) + 1);
        file = vol_src_open(files, (bp_uint16)selected, BP_OK);
        if (file == NULL) {
            report(files->problem, user);
            free(files);
            return BP_TARGET_CHECK_FAILED;
        }
        vol_src_close(files, file);
    }
    rc = bp_target_check_archive(&source, bp_target_check_profiles[target].profile,
                                  &result, report, user, progress, progress_user);
    vol_source_done(files);
    if (rc == BP_ERR_ABORTED) {
        free(files);
        return BP_TARGET_CHECK_CANCELLED;
    }
    if (rc != BP_OK) {
        report("Destination check could not verify the archive:", user);
        report(files->problem[0] != '\0' ? files->problem : bp_strerror(rc), user);
        free(files);
        return BP_TARGET_CHECK_FAILED;
    }
    free(files);
    if (selected >= 0 && result.volumes != 0 &&
        (unsigned)selected >= result.volumes - 1U) {
        report("The selected numbered file is outside the archive's volume set.", user);
        return BP_TARGET_CHECK_FAILED;
    }

    if (result.issues == 0) {
        sprintf(summary, "Compatible with %s (%lu entr%s, %u volume%s).",
                bp_target_check_profiles[target].label, (unsigned long)result.entries,
                result.entries == 1 ? "y" : "ies", result.volumes,
                result.volumes == 1 ? "" : "s");
    } else {
        sprintf(summary, "Does not meet the %s destination profile (%lu issue%s).",
                bp_target_check_profiles[target].label, result.issues,
                result.issues == 1 ? "" : "s");
    }
    report(summary, user);
    return result.issues == 0 ? BP_TARGET_CHECK_COMPATIBLE : BP_TARGET_CHECK_INCOMPATIBLE;
}

#endif
