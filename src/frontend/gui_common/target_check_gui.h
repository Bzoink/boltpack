/* Destination checker shared by the Linux and Windows FLTK applications.
 * Include after the frontend helpers for file I/O and progress windows.
 */
#ifndef BP_TARGET_CHECK_GUI_H
#define BP_TARGET_CHECK_GUI_H

#define BP_VOL_READ_ONLY
#ifdef _WIN32
#define BP_VOL_DIR_SEPS "/\\:"
#define BP_VOL_PATH_MAX 1024
#endif

static int vol_hook_exists(const char *path)
{
#ifdef _WIN32
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
#else
    struct stat st;
    return stat(path, &st) == 0;
#endif
}

static int vol_hook_interactive()
{
    return 0;
}

#include "../common/volume_files.h"
#undef BP_VOL_READ_ONLY
#include "../common/target_check_path.h"

static void target_check_append(const char *message, void *user)
{
    std::string &log = *static_cast<std::string *>(user);
    log += message;
    log += '\n';
}

static int target_check_progress(const bp_progress_t *entry, void *user)
{
    ProgressCtx *progress = static_cast<ProgressCtx *>(user);
    {
        std::lock_guard<std::mutex> lock(progress->mtx);
        snprintf(progress->file_buf, sizeof(progress->file_buf), "%.500s",
                 entry->file_name ? entry->file_name : "");
        snprintf(progress->count_buf, sizeof(progress->count_buf),
                 "Checking entry %lu of %lu",
                 (unsigned long)entry->file_index + 1U,
                 (unsigned long)entry->file_count);
        double total = u64_to_double(entry->archive_orig_total);
        if (total > 0) {
            double done = u64_to_double(entry->archive_orig_done) +
                          u64_to_double(entry->file_bytes_done);
            progress->pct = (float)std::min(done / total * 100.0, 100.0);
        }
    }
    return progress->cancelled.load() ? 1 : 0;
}

static int select_check_destination()
{
    Fl_Window dialog(390, 105, "Check Destination");
    dialog.set_modal();
    Fl_Choice choice(115, 10, 265, 26, "Destination");
    for (size_t i = 0; i < BP_TARGET_CHECK_COUNT; i++) {
        std::string label = bp_target_check_profiles[i].label;
        size_t slash = label.find('/');
        if (slash != std::string::npos) label.insert(slash, 1, '\\');
        choice.add(label.c_str());
    }
    choice.value(0);
    int target = -1;
    Fl_Button cancel(200, 61, 85, 30, "Cancel");
    cancel.callback([](Fl_Widget *widget, void *) { widget->window()->hide(); });
    Fl_Button check(295, 61, 85, 30, "Check");
    struct Selection { Fl_Choice *choice; int *target; } selection = { &choice, &target };
    check.callback([](Fl_Widget *widget, void *user) {
        Selection *selected = static_cast<Selection *>(user);
        *selected->target = selected->choice->value();
        widget->window()->hide();
    }, &selection);
    dialog.end();
    dialog.show();
    while (dialog.shown()) Fl::wait();
    return target;
}

static void menu_check_destination_cb(Fl_Widget *, void *)
{
    Fl_Native_File_Chooser chooser;
    chooser.title("Select BoltPack Archive or Volume");
    chooser.type(Fl_Native_File_Chooser::BROWSE_FILE);
    chooser.filter("BoltPack Archives\t*.{bolt,blt,blm,BOLT,BLT,BLM}\nArchive Volumes\t*.???");
    if (g_archive_open) chooser.preset_file(g_archive_path.c_str());
    if (chooser.show() != 0) return;
    std::string path = chooser.filename();
    int target = select_check_destination();
    if (target < 0) return;

    std::string log;
    ProgressCtx *progress = create_progress_window("Checking archive for destination...");
    int result = BP_TARGET_CHECK_FAILED;
    std::thread worker([&]() {
        result = bp_target_check_path(path.c_str(), (size_t)target, target_check_append, &log,
                                      target_check_progress, progress);
        progress->finished.store(true);
    });
    while (!progress->finished.load()) Fl::wait(0.05);
    worker.join();
    bool cancelled = progress->cancelled.load();
    destroy_progress_window(progress);
    if (cancelled || result == BP_TARGET_CHECK_CANCELLED) return;

    Fl_Text_Buffer buffer;
    buffer.text(log.c_str());
    Fl_Window dialog(600, 370, "Destination Check");
    dialog.set_modal();
    Fl_Text_Display display(10, 10, 580, 308);
    display.buffer(&buffer);
    display.wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);
    Fl_Button ok(500, 329, 90, 30, "OK");
    ok.callback([](Fl_Widget *widget, void *) { widget->window()->hide(); });
    dialog.end();
    dialog.show();
    while (dialog.shown()) Fl::wait();
}

#endif
