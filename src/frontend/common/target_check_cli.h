/* CLI entry point shared by the full Linux, Windows and macOS frontends. */
#ifndef BP_TARGET_CHECK_CLI_H
#define BP_TARGET_CHECK_CLI_H

#include "target_check_path.h"

#define BP_TARGET_CHECK_USAGE \
    "  check-target --target-profile=PROFILE ARCHIVE   Check an archive for a destination\n"

static void bp_target_check_print(const char *message, void *user)
{
    (void)user;
    puts(message);
}

static int bp_target_check_cli(int argc, char **argv)
{
    const char *profile;
    const char *archive;
    size_t i;
    if (argc == 3 && (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0)) {
        printf("Usage: boltpack check-target --target-profile=PROFILE ARCHIVE\nProfiles:");
        for (i = 0; i < BP_TARGET_CHECK_COUNT; i++)
            printf(" %s", bp_target_check_profiles[i].id);
        putchar('\n');
        return BP_TARGET_CHECK_COMPATIBLE;
    }
    if (argc == 4 && strncmp(argv[2], "--target-profile=", 17) == 0) {
        profile = argv[2] + 17;
        archive = argv[3];
    } else if (argc == 5 && strcmp(argv[2], "--target-profile") == 0) {
        profile = argv[3];
        archive = argv[4];
    } else {
        fputs("Usage: boltpack check-target --target-profile=PROFILE ARCHIVE\n", stderr);
        return BP_TARGET_CHECK_FAILED;
    }
    for (i = 0; i < BP_TARGET_CHECK_COUNT; i++) {
        if (strcmp(bp_target_check_profiles[i].id, profile) == 0)
            return bp_target_check_path(archive, i, bp_target_check_print, NULL, NULL, NULL);
    }
    fprintf(stderr, "boltpack: unsupported check-target profile: %s\n", profile);
    return BP_TARGET_CHECK_FAILED;
}

#endif
