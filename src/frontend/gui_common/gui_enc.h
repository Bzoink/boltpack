/*
 * gui_enc.h -- encrypted archives (format 8, experimental) for the FLTK GUIs (Linux and Windows).  Included by main.cpp only in a
 * build with BOLTPACK_ENCRYPTION (make ENABLE_ENCRYPTION=1 linux-gui, win64-fltk-gui, win32-fltk-gui); the plain build is unchanged
 * and refuses a format 8 archive.  The main.cpp that includes it defines, before the include: ProgressCtx, u64_to_double, the
 * preferences g_enc_kind, g_enc_profile and g_enc_keyfile, and (Windows) win_utf8_to_wide and a UTF-8 fopen.
 *
 *  - Reading: opening an archive looks at its format.  A format 8 archive needs a secret: a password typed in a dialog (up to
 *    four tries) or, for a key archive, a key file (the one named last, else a file chooser).  The secret is kept for the open
 *    archive only (validate, extract) and wiped when the archive is closed.  Only the main thread asks; the worker threads use
 *    the secret that is there.  A plain archive takes the old code path.
 *  - Writing: the Create dialog has an Encryption section.  The password is typed twice in a dialog after the choice of files,
 *    never stored; a key file is read from the path of the dialog.  The encrypted writer takes the entries instead of the plain
 *    one (stored, BoltLite, BoltLZ or Fluff; no compatibility profile).  The progress bar moves per file (the encrypted writer has
 *    no byte-level progress).
 *  - The password is typed text, normalised like the command line's: an archive made here opens on the command line with the
 *    same password and the other way round.
 *
 * Tested with test/linux_gui_enc_fixture.cpp and test/win_gui_enc_fixture.cpp (the worker paths with a preset secret) and
 * test/check_linux_gui_enc.py (the dialogs of the Linux GUI, driven with xdotool under Xvfb; the Windows dialogs have never been shown).
 *
 * Copyright (C) 2026 Tony Mattsson
 * Released under the BSD 2-Clause License
 */

#ifndef GUI_ENC_H
#define GUI_ENC_H

#include <FL/Fl_Secret_Input.H>
#include <FL/Fl_Return_Button.H>

extern "C" {
#include "../../core/archive_any.h"
#include "../../core/crypto/bp_password.h"
#include "../../core/crypto/bp_entropy.h"
}

struct GuiSecret {
    bp_uint8   bytes[BP_PASSWORD_MAX];
    bp_uint32  len;
    bool       have;
    int        kind;            /* 0 a password, 1 a key file */
};

static GuiSecret   g_sec;
static std::string g_sec_path;          /* the archive a typed or just created secret belongs to */
static std::string g_prompt_name;       /* the archive the dialogs talk about */
static bool        g_encrypt_on = false; /* the Create dialog asked for an encrypted archive */

static void gui_sec_wipe()
{
    bp_wipe(g_sec.bytes, (bp_uint32)sizeof g_sec.bytes);
    g_sec.len = 0;
    g_sec.have = false;
    g_sec.kind = 0;
    g_sec_path.clear();
    bp_enc_forget_keys();
}

/* Puts the secret of the archive on screen aside for as long as it lives, and brings it back when it ends unless released:
 * a create that is cancelled or fails must not take the open archive's secret with it. */
struct GuiSecretGuard {
    GuiSecret   keep;
    std::string path;
    bool        armed;
    GuiSecretGuard() : keep(g_sec), path(g_sec_path), armed(true) {}
    void release() { armed = false; }
    ~GuiSecretGuard()
    {
        if (armed) { g_sec = keep; g_sec_path = path; }
        bp_wipe(&keep, (bp_uint32)sizeof keep);
    }
};

/* ---- the format and key kind of an archive stream ------------------------------------------------------------------ */

/* The format version; for format 8 also the key header's kdf (0: a key file, 1: a password).  0 if it cannot be told. */
static int gui_enc_peek(bp_io_t *io, int *kdf)
{
    bp_uint8 h[38];
    *kdf = 0;
    if (io->seek == NULL || io->read == NULL || io->seek(io->handle, 0, 0) != 0 || io->read(io->handle, h, 6) != 6) return 0;
    if (h[0] != BP_MAGIC_0 || h[1] != BP_MAGIC_1 || h[2] != BP_MAGIC_2 || h[3] != BP_MAGIC_3) return 0;
    if (bp_read_le16(h + 4) == 8) {
        if (io->seek(io->handle, 0, 0) != 0 || io->read(io->handle, h, 38) != 38) return 0;
        *kdf = h[37];
        return 8;
    }
    return (int)bp_read_le16(h + 4);
}

/* ---- key files ------------------------------------------------------------------------------------------------------ */

static int gui_hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* A key file holds the 32 key bytes, or 64 hexadecimal digits and an optional line ending.  0 or -1. */
static int gui_load_key_file(const std::string &path)
{
    unsigned char raw[512];
    size_t n, i;
    FILE *f;
    int ok = 0;
    if (path.empty()) return -1;
    f = fopen(path.c_str(), "rb");
    if (f == NULL) return -1;
    n = fread(raw, 1, sizeof raw, f);
    fclose(f);
    if (n == 32) {
        memcpy(g_sec.bytes, raw, 32);
        ok = 1;
    } else {
        while (n > 0 && (raw[n - 1] == '\n' || raw[n - 1] == '\r' || raw[n - 1] == ' ' || raw[n - 1] == '\t')) n--;
        if (n == 64) {
            ok = 1;
            for (i = 0; i < 32; i++) {
                int h = gui_hexval(raw[2 * i]), l = gui_hexval(raw[2 * i + 1]);
                if (h < 0 || l < 0) { ok = 0; break; }
                g_sec.bytes[i] = (bp_uint8)((h << 4) | l);
            }
        }
    }
    bp_wipe(raw, (bp_uint32)sizeof raw);
    if (!ok) { bp_wipe(g_sec.bytes, 32); return -1; }
    g_sec.len = 32;
    g_sec.have = true;
    g_sec.kind = 1;
    return 0;
}

/* Write a new random 256-bit key as 64 hexadecimal digits and a line ending, mode 0600; an existing file is never replaced. */
static int gui_make_key_file(const std::string &path)
{
    bp_uint8 key[32];
    char text[65];
    const char *hex = "0123456789abcdef";
    int i, ok;
    if (bp_random_secret(key, 32) != BP_CRYPTO_OK) return -1;
    for (i = 0; i < 32; i++) { text[2 * i] = hex[key[i] >> 4]; text[2 * i + 1] = hex[key[i] & 15]; }
    text[64] = '\n';
    bp_wipe(key, (bp_uint32)sizeof key);
#ifdef _WIN32
    {   /* binary, so the file is the same 65 bytes as on Linux; it inherits the permissions of its folder (there is no mode here) */
        std::wstring w;
        HANDLE h;
        DWORD wrote = 0;
        if (!win_utf8_to_wide(path.c_str(), &w)) { bp_wipe(text, (bp_uint32)sizeof text); return -1; }
        h = CreateFileW(w.c_str(), GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) { bp_wipe(text, (bp_uint32)sizeof text); return -1; }
        ok = WriteFile(h, text, 65, &wrote, NULL) && wrote == 65;
        ok = CloseHandle(h) && ok;
        bp_wipe(text, (bp_uint32)sizeof text);
        if (!ok) DeleteFileW(w.c_str());
    }
#else
    {
        int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd < 0) { bp_wipe(text, (bp_uint32)sizeof text); return -1; }
        ok = write(fd, text, 65) == 65;
        ok = close(fd) == 0 && ok;
        bp_wipe(text, (bp_uint32)sizeof text);
        if (!ok) unlink(path.c_str());
    }
#endif
    return ok ? 0 : -1;
}

/* A file chooser for a key file ("" if cancelled). */
static std::string gui_choose_key_file(const char *title, bool save)
{
    Fl_Native_File_Chooser c;
    c.title(title);
    c.type(save ? Fl_Native_File_Chooser::BROWSE_SAVE_FILE : Fl_Native_File_Chooser::BROWSE_FILE);
    if (c.show() != 0) return std::string();
    return std::string(c.filename() ? c.filename() : "");
}

/* ---- the password dialog -------------------------------------------------------------------------------------------- */

struct GuiPwDlg {
    Fl_Window       *win;
    Fl_Secret_Input *in1, *in2;
    bool             confirm;
    int              done;      /* 0 open, 1 OK, 2 cancelled */
};

static void gui_pw_ok_cb(Fl_Widget *, void *data)
{
    GuiPwDlg *d = (GuiPwDlg *)data;
    if (d->in1->value()[0] == '\0') { fl_alert("A password cannot be empty."); return; }
    if (d->confirm && strcmp(d->in1->value(), d->in2->value()) != 0) {
        fl_alert("The two passwords differ.");
        d->in1->value("");
        d->in2->value("");
        return;
    }
    d->done = 1;
    d->win->hide();
}

static void gui_pw_cancel_cb(Fl_Widget *, void *data)
{
    GuiPwDlg *d = (GuiPwDlg *)data;
    d->done = 2;
    d->win->hide();
}

/* Ask for a password (twice if confirm) and leave it in g_sec as password bytes.  0 ok, 1 cancelled, -1 not acceptable. */
static int gui_ask_password(const char *message, bool confirm)
{
    GuiPwDlg d;
    int W = 440, H = confirm ? 190 : 150, rc;
    d.confirm = confirm;
    d.done = 0;
    d.win = new Fl_Window(Fl::w() / 2 - W / 2, Fl::h() / 2 - H / 2, W, H, confirm ? "BoltPack - new password" : "BoltPack - password");
    d.win->set_modal();
    {
        Fl_Box *m = new Fl_Box(12, 8, W - 24, 44, message);
        m->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    }
    d.in1 = new Fl_Secret_Input(12, 62, W - 24, 26);
    d.in2 = NULL;
    if (confirm) {
        new Fl_Box(12, 94, W - 24, 18, "Again:");
        d.in2 = new Fl_Secret_Input(12, 114, W - 24, 26);
    }
    {
        Fl_Return_Button *ok = new Fl_Return_Button(W / 2 - 90, H - 38, 80, 28, "OK");
        Fl_Button *cn = new Fl_Button(W / 2 + 10, H - 38, 80, 28, "Cancel");
        ok->callback(gui_pw_ok_cb, &d);
        cn->callback(gui_pw_cancel_cb, &d);
        d.win->callback(gui_pw_cancel_cb, &d);
    }
    d.win->end();
    d.win->show();
    Fl::focus(d.in1);
    while (d.win->shown()) Fl::wait();
    rc = 1;
    if (d.done == 1) {
        bp_uint32 olen = 0;
        rc = bp_password_bytes((const bp_uint8 *)d.in1->value(), (bp_uint32)strlen(d.in1->value()), BP_PW_FROM_PROMPT,
                               g_sec.bytes, &olen);
        if (rc == BP_PW_OK) {
            g_sec.len = olen;
            g_sec.have = true;
            g_sec.kind = 0;
            rc = 0;
        } else {
            fl_alert("That password cannot be used (it is longer than 1,024 bytes, or not valid text).");
            rc = -1;
        }
    }
    /* The widgets hold the typed text: overwrite it in place, then empty them, before the window goes.  FLTK may keep other copies
     * (its undo buffer, the X server's input) that this program cannot reach. */
    {
        Fl_Secret_Input *w[2] = { d.in1, d.in2 };
        for (int i = 0; i < 2; i++) {
            if (w[i] == NULL) continue;
            std::string junk(strlen(w[i]->value()), 'x');
            w[i]->value(junk.c_str());
            w[i]->value("");
        }
    }
    delete d.win;
    return rc;
}

/* ---- reading --------------------------------------------------------------------------------------------------------- */

static bp_io_t *gui_single_open(void *user, bp_uint16 number, int reason)
{
    (void)number;
    return reason == BP_OK ? (bp_io_t *)user : NULL;
}

static void gui_single_close(void *user, bp_io_t *io)
{
    (void)user;
    (void)io;
}

static void gui_single_source(bp_volume_source_t *src, bp_io_t *io)
{
    src->open = gui_single_open;
    src->close = gui_single_close;
    src->user = io;
}

static void gui_params(bp_any_params_t *par)
{
    memset(par, 0, sizeof *par);
    par->secret = g_sec.have ? g_sec.bytes : NULL;
    par->secret_len = g_sec.len;
}

/* Get the secret of an encrypted archive from the user, unless there is one.  Main thread only.  BP_OK, BP_ERR_ABORTED if
 * cancelled, BP_ERR_PASSWORD if no usable secret was found. */
static int gui_secret_for(int kdf, bool wrong)
{
    if (g_sec.have) return BP_OK;
    if (kdf == 0) {
        std::string path;
        if (!wrong && !g_enc_keyfile.empty() && gui_load_key_file(g_enc_keyfile) == 0) return BP_OK;
        path = gui_choose_key_file("Key file of this archive", false);
        if (path.empty()) return BP_ERR_ABORTED;
        if (gui_load_key_file(path) != 0) {
            fl_alert("That is not a key file (a key is 32 bytes or 64 hexadecimal digits).");
            return BP_ERR_PASSWORD;
        }
        g_enc_keyfile = path;
        return BP_OK;
    } else {
        char msg[1200];
        int rc;
        snprintf(msg, sizeof msg, "%s%s\n%.300s", wrong ? "That password does not open this archive. Try again.\n" : "",
                 "This archive is encrypted. Password:", g_prompt_name.c_str());
        rc = gui_ask_password(msg, false);
        return rc == 0 ? BP_OK : (rc > 0 ? BP_ERR_ABORTED : BP_ERR_PASSWORD);
    }
}

static int gui_info(bp_io_t *io, bp_archive_info_t *info, bp_uint32 *sidecars)
{
    bp_volume_source_t src;
    bp_any_params_t par;
    int kdf, rc, tries = 0;
    if (gui_enc_peek(io, &kdf) != 8) {
        gui_sec_wipe();
        return bp_archive_info_ex(io, info, sidecars);
    }
    gui_single_source(&src, io);
    for (;;) {
        rc = gui_secret_for(kdf, tries > 0);
        if (rc != BP_OK) return rc;
        gui_params(&par);
        rc = bp_any_info_volumes(&src, &par, info, sidecars);
        if (rc == BP_ERR_PASSWORD && tries < 3) {
            gui_sec_wipe();
            tries++;
            continue;
        }
        if (rc == BP_ERR_PASSWORD) gui_sec_wipe();
        return rc;
    }
}

static int gui_list(bp_io_t *io, bp_list_fn fn, void *user)
{
    bp_volume_source_t src;
    bp_any_params_t par;
    int kdf;
    if (gui_enc_peek(io, &kdf) != 8) return bp_archive_list(io, fn, user);
    gui_single_source(&src, io);
    gui_params(&par);
    return bp_any_list_volumes(&src, &par, fn, user);
}

static int gui_test_progress(bp_io_t *io, bp_test_fn fn, void *user, bp_progress_fn pfn, void *pdata)
{
    bp_volume_source_t src;
    bp_any_params_t par;
    int kdf;
    if (gui_enc_peek(io, &kdf) != 8) return bp_archive_test_progress(io, fn, user, pfn, pdata);
    gui_single_source(&src, io);
    gui_params(&par);
    return bp_any_test_volumes(&src, &par, fn, user, pfn, pdata);
}

static int gui_extract_all_ex(bp_io_t *io, bp_extract_fn open_fn, bp_extract_done_status_fn done_fn, bp_progress_fn pfn, void *user)
{
    bp_volume_source_t src;
    bp_any_params_t par;
    int kdf;
    if (gui_enc_peek(io, &kdf) != 8) return bp_archive_extract_all_ex(io, open_fn, done_fn, pfn, user);
    gui_single_source(&src, io);
    gui_params(&par);
    return bp_any_extract_volumes(&src, &par, open_fn, done_fn, pfn, user);
}

/* ---- writing --------------------------------------------------------------------------------------------------------- */

static bp_enc_writer_t *g_enc_wr = NULL;
static ProgressCtx     *g_enc_pctx = NULL;     /* the create worker's progress, for the per-file steps */
static double           g_enc_done_bytes = 0;
static unsigned long    g_enc_entries = 0;

static void gui_enc_abandon()
{
    if (g_enc_wr != NULL) { bp_enc_close(g_enc_wr); g_enc_wr = NULL; }
}

/* The secret for a new encrypted archive from the Create dialog's settings: the key file, or a password typed twice. */
static bool gui_enc_new_secret()
{
    gui_sec_wipe();
    if (g_enc_kind == 1) {
        if (g_enc_keyfile.empty() || gui_load_key_file(g_enc_keyfile) != 0) {
            fl_alert("The key file cannot be read (a key is 32 bytes or 64 hexadecimal digits):\n%s",
                     g_enc_keyfile.empty() ? "(none chosen)" : g_enc_keyfile.c_str());
            return false;
        }
        return true;
    }
    return gui_ask_password("Password for the new encrypted archive.\nThere is no way to recover the files if it is lost.", true) == 0;
}

static int gui_enc_open_writer(bp_io_t *io, int method, int level, bp_uint32 block_size)
{
    bp_enc_create_t p;
    int rc;
    memset(&p, 0, sizeof p);
    p.secret = g_sec.bytes;
    p.secret_len = g_sec.len;
    p.block_size = 0;                    /* the largest block the suite allows (the GUI's level only picks the codec's effort here) */
    (void)block_size;
    if (g_sec.kind == 1) {
        p.kdf = BP_KDF_NONE;
        p.aead = BP_SUITE_S2;
    } else {
        p.kdf = BP_KDF_ARGON2ID;
        p.aead = BP_SUITE_S1;
        p.norm_version = BP_NORM_VERSION;
        p.lanes = 1;
        if (g_enc_profile == 0) { p.m_cost_kib = 19456UL; p.t_cost = 2; }
        else if (g_enc_profile == 2) { p.m_cost_kib = 262144UL; p.t_cost = 4; }
        else { p.m_cost_kib = 65536UL; p.t_cost = 3; }
    }
    rc = bp_enc_create(&g_enc_wr, io, &p);
    if (rc == BP_OK) rc = bp_enc_set_method(g_enc_wr, (bp_uint8)method, (bp_uint8)level);
    if (rc != BP_OK) gui_enc_abandon();
    g_enc_done_bytes = 0;
    g_enc_entries = 0;
    return rc;
}

static int gui_add_entry_ex(bp_archive_t *ar, const char *name, bp_uint8 type, bp_uint8 platform, bp_io_t *io, bp_uint64 size,
                            bp_uint64 mtime, bp_uint16 flags)
{
    int rc;
    if (g_enc_wr == NULL) return bp_archive_add_entry_ex(ar, name, type, platform, io, size, mtime, flags);
    if (g_enc_pctx != NULL && type != BP_TYPE_META) {      /* one step per entry: the worker has no byte progress here */
        std::lock_guard<std::mutex> lk(g_enc_pctx->mtx);
        snprintf(g_enc_pctx->file_buf, sizeof g_enc_pctx->file_buf, "%.500s", name);
        snprintf(g_enc_pctx->count_buf, sizeof g_enc_pctx->count_buf, "Entry %lu of %lu", g_enc_entries + 1, g_enc_pctx->total_files);
    }
    rc = bp_enc_add_entry(g_enc_wr, name, type, platform, io, size, mtime, flags);
    if (rc == BP_OK && type != BP_TYPE_META) {
        g_enc_entries++;
        g_enc_done_bytes += u64_to_double(size);
        if (g_enc_pctx != NULL) {
            std::lock_guard<std::mutex> lk(g_enc_pctx->mtx);
            g_enc_pctx->pct = g_enc_pctx->total_bytes > 0 ? (float)(g_enc_done_bytes / g_enc_pctx->total_bytes * 100.0) : 0.0f;
            if (g_enc_pctx->pct > 100.0f) g_enc_pctx->pct = 100.0f;
        }
    }
    return rc;
}
#define bp_archive_add_entry_ex gui_add_entry_ex

static int gui_finalize(bp_archive_t *ar)
{
    int rc;
    if (g_enc_wr == NULL) return bp_archive_finalize(ar);
    rc = bp_enc_finalize(g_enc_wr);
    bp_enc_close(g_enc_wr);
    g_enc_wr = NULL;
    return rc;
}

#endif /* GUI_ENC_H */
