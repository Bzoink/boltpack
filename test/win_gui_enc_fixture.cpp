/* Exercise the encrypting Windows FLTK GUI's worker paths without a window (under Wine): the secret is preset instead of asked for.
 * Same commands and output as test/linux_gui_enc_fixture.cpp, so test/check_linux_gui_enc.py runs against both.
 *
 *   fixture create ARCHIVE INPUT KIND SECRETFILE [METHOD]   an encrypted archive from INPUT (KIND: pw or key)
 *   fixture list ARCHIVE KIND SECRETFILE                    the names, through the GUI's list function
 *   fixture test ARCHIVE KIND SECRETFILE                    the GUI's validate worker
 *   fixture x ARCHIVE OUTDIR KIND SECRETFILE                the GUI's extract driver
 *   fixture info ARCHIVE KIND SECRETFILE                    what the Information dialog reads (gui_info)
 *   fixture netx ARCHIVE OUTDIR KIND SECRETFILE             the network receive window's extract entry (must refuse format 8)
 *
 * A password file holds the typed text (UTF-8, no line ending); a key file the key as 64 hex digits.  Exit 0 on success.
 */
#define main boltpack_fltk_main
#include "../src/frontend/win_gui_fltk/main.cpp"
#undef main

static bool read_secret(const char *kind, const char *file)
{
    gui_sec_wipe();
    if (strcmp(kind, "key") == 0) return gui_load_key_file(file) == 0;
    {
        char text[2048];
        size_t n;
        bp_uint32 olen = 0;
        FILE *f = fopen(file, "rb");
        if (!f) return false;
        n = fread(text, 1, sizeof text - 1, f);
        fclose(f);
        text[n] = '\0';
        if (bp_password_bytes((const bp_uint8 *)text, (bp_uint32)n, BP_PW_FROM_PROMPT, g_sec.bytes, &olen) != BP_PW_OK) return false;
        g_sec.len = olen;
        g_sec.have = true;
        g_sec.kind = 0;
        return true;
    }
}

int main(int argc, char **argv)
{
    int rc = 2;
    if (argc < 5) return 2;
    bp_compress_init();
    if (strcmp(argv[1], "create") == 0 && argc >= 6) {
        ProgressCtx progress;
        progress.cancelled.store(false);
        progress.finished.store(false);
        progress.pct = 0;
        progress.total_bytes = 0;
        progress.total_files = 1;
        CreateWork work;
        if (!read_secret(argv[4], argv[5])) return 3;
        g_enc_profile = 0;                       /* the fast password profile, so the test is quick */
        work.input_files.push_back(argv[3]);
        work.out_path = argv[2];
        work.pctx = &progress;
        work.method = argc > 6 ? atoi(argv[6]) : BP_METHOD_BOLTLZ;
        work.level = 1;
        work.use_interchange_profile = false;
        work.target_profile = TARGET_PROFILE_NONE;
        work.target_auto_rename = false;
        work.use_fast_fluff = false;
        work.encrypt = true;
        work.output_fp = NULL;
        work.result = BP_OK;
        create_worker(&work);
        rc = work.result;
    } else if (strcmp(argv[1], "list") == 0 && argc >= 5) {
        FILE *fp = fopen(argv[2], "rb");
        bp_io_t io;
        if (!fp || !read_secret(argv[3], argv[4])) return 3;
        bp_io_from_file(&io, fp);
        g_entries.clear();
        rc = gui_list(&io, list_cb, NULL);
        for (size_t i = 0; rc == BP_OK && i < g_entries.size(); i++) printf("entry %s %.0f\n", g_entries[i].name.c_str(), g_entries[i].orig_size);
        fclose(fp);
    } else if (strcmp(argv[1], "test") == 0 && argc >= 5) {
        ValidateWork work;
        if (!read_secret(argv[3], argv[4])) return 3;
        work.archive_path = argv[2];
        work.result = BP_OK;
        validate_worker(&work);
        rc = work.result;
    } else if (strcmp(argv[1], "info") == 0 && argc >= 5) {
        FILE *fp = fopen(argv[2], "rb");
        bp_io_t io;
        bp_archive_info_t info;
        bp_uint32 sidecars = 0;
        if (!fp || !read_secret(argv[3], argv[4])) return 3;
        bp_io_from_file(&io, fp);
        memset(&info, 0, sizeof info);
        rc = gui_info(&io, &info, &sidecars);
        if (rc == BP_OK)
            printf("version=%u entries=%lu dirs=%lu sidecars=%lu orig=%.0f comp=%.0f\n", (unsigned)info.version, (unsigned long)info.entry_count,
                   (unsigned long)info.dir_count, (unsigned long)sidecars, u64_to_double(info.total_original), u64_to_double(info.total_compressed));
        fclose(fp);
    } else if (strcmp(argv[1], "netx") == 0 && argc >= 6) {
        FILE *fp = fopen(argv[2], "rb");
        bp_io_t io;
        if (!fp || !read_secret(argv[4], argv[5])) return 3;
        bp_io_from_file(&io, fp);
        rc = gui_extract_io(&io, argv[3], 1, NULL);
        fclose(fp);
    } else if (strcmp(argv[1], "x") == 0 && argc >= 6) {
        FILE *fp = fopen(argv[2], "rb");
        bp_io_t io;
        if (!fp || !read_secret(argv[4], argv[5])) return 3;
        bp_io_from_file(&io, fp);
        ExtractCtx ctx;
        if (utf8_windows_path(argv[3], &ctx.dest_dir) != BP_OK) return 3;
        rc = extract_with_preflight(&io, &ctx, NULL);
        fclose(fp);
    }
    fprintf(stderr, "result: %d (%s)\n", rc, bp_strerror(rc));
    gui_sec_wipe();
    return rc == BP_OK ? 0 : 1;
}
