/*
 * wcx_ui.h -- the plugin's dialogs, built in memory (no resource file): the packer options dialog that Total Commander opens
 * from "Configure" (ConfigurePacker), and the password dialog.  Never run on a real Total Commander; the options are tested
 * only by settings read back, and the dialogs by hand under Wine.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Released under the BSD 2-Clause License
 */

#ifndef WCX_UI_H
#define WCX_UI_H

#include <commdlg.h>
#ifdef BOLTPACK_ENCRYPTION
#include "../../core/crypto/bp_crypto.h"
#include "../../core/crypto/bp_entropy.h"
#endif

/* ---- an in-memory dialog template ------------------------------------------------------------------------------ */

typedef struct {
    unsigned char *buf;
    size_t len, cap;
    int failed;
} wcx_dlg_t;

static void wcx_dlg_put(wcx_dlg_t *d, const void *p, size_t n)
{
    if (d->failed) return;
    if (d->len + n > d->cap) {
        size_t cap = d->cap ? d->cap * 2 : 2048;
        unsigned char *nb;
        while (cap < d->len + n) cap *= 2;
        nb = (unsigned char *)realloc(d->buf, cap);
        if (nb == NULL) { d->failed = 1; return; }
        d->buf = nb;
        d->cap = cap;
    }
    memcpy(d->buf + d->len, p, n);
    d->len += n;
}

static void wcx_dlg_w16(wcx_dlg_t *d, unsigned v) { unsigned short w = (unsigned short)v; wcx_dlg_put(d, &w, 2); }
static void wcx_dlg_w32(wcx_dlg_t *d, unsigned long v) { DWORD w = (DWORD)v; wcx_dlg_put(d, &w, 4); }
static void wcx_dlg_str(wcx_dlg_t *d, const WCHAR *s) { wcx_dlg_put(d, s, (wcslen(s) + 1) * sizeof(WCHAR)); }
static void wcx_dlg_align(wcx_dlg_t *d)
{
    unsigned char zero = 0;
    while (!d->failed && d->len % 4 != 0) wcx_dlg_put(d, &zero, 1);
}

/* DLGTEMPLATE: style, exstyle, item count (patched by wcx_dlg_end), x, y, cx, cy, no menu, default class, title, font. */
static void wcx_dlg_begin(wcx_dlg_t *d, const WCHAR *title, int x, int y, int cx, int cy)
{
    memset(d, 0, sizeof *d);
    wcx_dlg_w32(d, WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_SETFONT | DS_CENTER | DS_SETFOREGROUND);
    wcx_dlg_w32(d, 0);
    wcx_dlg_w16(d, 0);
    wcx_dlg_w16(d, (unsigned)x); wcx_dlg_w16(d, (unsigned)y); wcx_dlg_w16(d, (unsigned)cx); wcx_dlg_w16(d, (unsigned)cy);
    wcx_dlg_w16(d, 0);
    wcx_dlg_w16(d, 0);
    wcx_dlg_str(d, title);
    wcx_dlg_w16(d, 9);
    wcx_dlg_str(d, L"MS Shell Dlg");
}

/* cls: 0x0080 button, 0x0081 edit, 0x0082 static, 0x0085 combo box */
static void wcx_dlg_item(wcx_dlg_t *d, unsigned cls, unsigned long style, unsigned id, int x, int y, int cx, int cy,
                         const WCHAR *text)
{
    unsigned short *count;
    wcx_dlg_align(d);
    wcx_dlg_w32(d, style | WS_CHILD | WS_VISIBLE);
    wcx_dlg_w32(d, 0);
    wcx_dlg_w16(d, (unsigned)x); wcx_dlg_w16(d, (unsigned)y); wcx_dlg_w16(d, (unsigned)cx); wcx_dlg_w16(d, (unsigned)cy);
    wcx_dlg_w16(d, id);
    wcx_dlg_w16(d, 0xFFFF);
    wcx_dlg_w16(d, cls);
    wcx_dlg_str(d, text);
    wcx_dlg_w16(d, 0);
    if (!d->failed) {
        count = (unsigned short *)(d->buf + 8);        /* cdit sits after style and exstyle */
        (*count)++;
    }
}

static INT_PTR wcx_dlg_run(wcx_dlg_t *d, HWND parent, DLGPROC proc, LPARAM param)
{
    INT_PTR r = -1;
    if (!d->failed) r = DialogBoxIndirectParamW(GetModuleHandleW(NULL), (LPCDLGTEMPLATEW)d->buf, parent, proc, param);
    free(d->buf);
    d->buf = NULL;
    return r;
}

#define WCX_BUTTON 0x0080
#define WCX_EDIT   0x0081
#define WCX_STATIC 0x0082
#define WCX_COMBO  0x0085

/* ---- the options dialog ----------------------------------------------------------------------------------------- */

#define WCX_ID_METHOD   101
#define WCX_ID_LEVEL    102
#define WCX_ID_KIND_PW  111
#define WCX_ID_KIND_KEY 112
#define WCX_ID_KEYFILE  113
#define WCX_ID_BROWSE   114
#define WCX_ID_NEWKEY   115
#define WCX_ID_PROFILE  117

#ifdef BOLTPACK_ENCRYPTION
static void wcx_ui_key_enable(HWND h)
{
    int key = SendDlgItemMessageW(h, WCX_ID_KIND_KEY, BM_GETCHECK, 0, 0) == BST_CHECKED;
    EnableWindow(GetDlgItem(h, WCX_ID_KEYFILE), key);
    EnableWindow(GetDlgItem(h, WCX_ID_BROWSE), key);
    EnableWindow(GetDlgItem(h, WCX_ID_NEWKEY), key);
    EnableWindow(GetDlgItem(h, WCX_ID_PROFILE), !key);
}

/* Write a new random 256-bit key as 64 hexadecimal digits and a line ending; an existing file is never replaced. */
static int wcx_ui_make_key(const WCHAR *path)
{
    bp_uint8 key[32];
    char text[65];
    const char *hex = "0123456789abcdef";
    HANDLE f;
    DWORD wrote = 0;
    int i, ok;
    if (bp_random_secret(key, 32) != BP_CRYPTO_OK) return -1;
    for (i = 0; i < 32; i++) { text[2 * i] = hex[key[i] >> 4]; text[2 * i + 1] = hex[key[i] & 15]; }
    text[64] = '\n';
    bp_wipe(key, (bp_uint32)sizeof key);
    f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { bp_wipe(text, (bp_uint32)sizeof text); return -1; }
    ok = WriteFile(f, text, 65, &wrote, NULL) && wrote == 65;
    ok = CloseHandle(f) && ok;
    bp_wipe(text, (bp_uint32)sizeof text);
    if (!ok) DeleteFileW(path);
    return ok ? 0 : -1;
}
#endif

static INT_PTR CALLBACK wcx_options_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)lp;
    switch (msg) {
    case WM_INITDIALOG: {
        static const WCHAR *methods[] = { L"Stored (no compression)", L"BoltLite (small memory)", L"BoltLZ (fast, default)",
                                          L"Fluff (best ratio)" };
        int i;
        for (i = 0; i < 4; i++) SendDlgItemMessageW(h, WCX_ID_METHOD, CB_ADDSTRING, 0, (LPARAM)methods[i]);
        SendDlgItemMessageW(h, WCX_ID_METHOD, CB_SETCURSEL, (WPARAM)get_compression_method(), 0);
        SendDlgItemMessageW(h, WCX_ID_LEVEL, CB_ADDSTRING, 0, (LPARAM)L"0 (default)");
        SendDlgItemMessageW(h, WCX_ID_LEVEL, CB_ADDSTRING, 0, (LPARAM)L"1 (fast)");
        for (i = 2; i <= 9; i++) {
            WCHAR t[4];
            t[0] = (WCHAR)(L'0' + i); t[1] = L'\0';
            SendDlgItemMessageW(h, WCX_ID_LEVEL, CB_ADDSTRING, 0, (LPARAM)t);
        }
        SendDlgItemMessageW(h, WCX_ID_LEVEL, CB_SETCURSEL, (WPARAM)wcx_get_level(), 0);
#ifdef BOLTPACK_ENCRYPTION
        {
            WCHAR path[WCX_MAX_PATH * 2];
            static const WCHAR *profiles[] = { L"Fast (19 MiB of memory)", L"Standard (64 MiB)", L"Strong (256 MiB)" };
            for (i = 0; i < 3; i++) SendDlgItemMessageW(h, WCX_ID_PROFILE, CB_ADDSTRING, 0, (LPARAM)profiles[i]);
            SendDlgItemMessageW(h, WCX_ID_PROFILE, CB_SETCURSEL, (WPARAM)wcx_get_kdf_profile(), 0);
            SendDlgItemMessageW(h, wcx_get_encrypt_kind() ? WCX_ID_KIND_KEY : WCX_ID_KIND_PW, BM_SETCHECK, BST_CHECKED, 0);
            wcx_reg_get_string("KeyFile", path, sizeof path / sizeof path[0]);
            SetDlgItemTextW(h, WCX_ID_KEYFILE, path);
            wcx_ui_key_enable(h);
        }
#endif
        return TRUE;
    }
    case WM_COMMAND:
#ifdef BOLTPACK_ENCRYPTION
        if (LOWORD(wp) == WCX_ID_KIND_PW || LOWORD(wp) == WCX_ID_KIND_KEY) {
            wcx_ui_key_enable(h);
            return TRUE;
        }
        if (LOWORD(wp) == WCX_ID_BROWSE || LOWORD(wp) == WCX_ID_NEWKEY) {
            WCHAR path[WCX_MAX_PATH * 2];
            OPENFILENAMEW o;
            int make = LOWORD(wp) == WCX_ID_NEWKEY;
            GetDlgItemTextW(h, WCX_ID_KEYFILE, path, sizeof path / sizeof path[0]);
            memset(&o, 0, sizeof o);
            o.lStructSize = sizeof o;
            o.hwndOwner = h;
            o.lpstrFile = path;
            o.nMaxFile = sizeof path / sizeof path[0];
            o.lpstrTitle = make ? L"New key file (an existing file is never replaced)" : L"Key file";
            o.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | (make ? 0 : OFN_FILEMUSTEXIST);
            if (make ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o)) {
                if (make && wcx_ui_make_key(path) != 0) {
                    MessageBoxW(h, L"The key file could not be made (does it already exist?).", L"BoltPack", MB_OK | MB_ICONERROR);
                    return TRUE;
                }
                SetDlgItemTextW(h, WCX_ID_KEYFILE, path);
            }
            return TRUE;
        }
#endif
        if (LOWORD(wp) == IDOK) {
            LRESULT m = SendDlgItemMessageW(h, WCX_ID_METHOD, CB_GETCURSEL, 0, 0);
            LRESULT l = SendDlgItemMessageW(h, WCX_ID_LEVEL, CB_GETCURSEL, 0, 0);
            int ok = 1;
            if (m < 0 || m > 3) m = 2;
            if (l < 0 || l > 9) l = 0;
            ok = set_compression_method((int)m) == 0 && wcx_set_level((int)l) == 0;
#ifdef BOLTPACK_ENCRYPTION
            {
                WCHAR path[WCX_MAX_PATH * 2];
                int key = SendDlgItemMessageW(h, WCX_ID_KIND_KEY, BM_GETCHECK, 0, 0) == BST_CHECKED;
                LRESULT p = SendDlgItemMessageW(h, WCX_ID_PROFILE, CB_GETCURSEL, 0, 0);
                GetDlgItemTextW(h, WCX_ID_KEYFILE, path, sizeof path / sizeof path[0]);
                if (p < 0 || p > 2) p = 1;
                if (key && path[0] == L'\0') {
                    MessageBoxW(h, L"Choose a key file, or select Password.", L"BoltPack", MB_OK | MB_ICONWARNING);
                    return TRUE;
                }
                ok = ok && wcx_reg_set_dword("EncryptKind", key ? 1 : 0) == 0 && wcx_reg_set_dword("KdfProfile", (DWORD)p) == 0 &&
                     wcx_reg_set_string("KeyFile", path) == 0;
            }
#endif
            if (!ok) MessageBoxW(h, L"The settings could not be saved to the registry.", L"BoltPack", MB_OK | MB_ICONERROR);
            EndDialog(h, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) { EndDialog(h, IDCANCEL); return TRUE; }
        break;
    }
    return FALSE;
}

static void wcx_show_options(HWND parent)
{
    wcx_dlg_t d;
    int y = 8;
#ifdef BOLTPACK_ENCRYPTION
    wcx_dlg_begin(&d, L"BoltPack packer options", 0, 0, 262, 188);
#else
    wcx_dlg_begin(&d, L"BoltPack packer options", 0, 0, 262, 90);
#endif
    wcx_dlg_item(&d, WCX_STATIC, SS_LEFT, 100, 8, y + 2, 70, 10, L"Compression:");
    wcx_dlg_item(&d, WCX_COMBO, CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, WCX_ID_METHOD, 80, y, 172, 80, L"");
    y += 18;
    wcx_dlg_item(&d, WCX_STATIC, SS_LEFT, 103, 8, y + 2, 70, 10, L"Level:");
    wcx_dlg_item(&d, WCX_COMBO, CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, WCX_ID_LEVEL, 80, y, 172, 80, L"");
    y += 18;
    wcx_dlg_item(&d, WCX_STATIC, SS_LEFT, 104, 8, y, 244, 20,
                 L"BoltLZ: 1 is fast, 2 to 9 balanced. Fluff: its level (1 to 9). 0 is the codec's default.");
    y += 24;
#ifdef BOLTPACK_ENCRYPTION
    wcx_dlg_item(&d, WCX_BUTTON, BS_GROUPBOX, 110, 6, y, 250, 86, L"Encrypted archives (experimental)");
    wcx_dlg_item(&d, WCX_STATIC, SS_LEFT, 118, 12, y + 11, 238, 10, L"Used when Encrypt is ticked in the Pack files dialog.");
    wcx_dlg_item(&d, WCX_BUTTON, BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, WCX_ID_KIND_PW, 12, y + 23, 96, 10,
                 L"Password (asked for)");
    wcx_dlg_item(&d, WCX_STATIC, SS_LEFT, 119, 112, y + 24, 40, 10, L"Strength:");
    wcx_dlg_item(&d, WCX_COMBO, CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, WCX_ID_PROFILE, 154, y + 21, 98, 60, L"");
    wcx_dlg_item(&d, WCX_BUTTON, BS_AUTORADIOBUTTON, WCX_ID_KIND_KEY, 12, y + 39, 60, 10, L"Key file:");
    wcx_dlg_item(&d, WCX_EDIT, ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, WCX_ID_KEYFILE, 74, y + 37, 178, 12, L"");
    wcx_dlg_item(&d, WCX_BUTTON, BS_PUSHBUTTON | WS_TABSTOP, WCX_ID_BROWSE, 74, y + 54, 50, 14, L"Browse...");
    wcx_dlg_item(&d, WCX_BUTTON, BS_PUSHBUTTON | WS_TABSTOP, WCX_ID_NEWKEY, 128, y + 54, 62, 14, L"New key...");
    y += 94;
#endif
    wcx_dlg_item(&d, WCX_BUTTON, BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, 148, y, 50, 14, L"OK");
    wcx_dlg_item(&d, WCX_BUTTON, BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL, 202, y, 50, 14, L"Cancel");
    wcx_dlg_run(&d, parent, wcx_options_proc, 0);
}

/* ---- the password dialog ---------------------------------------------------------------------------------------- */

#ifdef BOLTPACK_ENCRYPTION

#define WCX_PW_ID1 201
#define WCX_PW_ID2 202

typedef struct {
    const WCHAR *archive;
    int confirm;
    int wrong;
    WCHAR *out;           /* the typed password, UTF-16 (the caller wipes it) */
    int out_cap;
} wcx_pw_dlg_t;

static INT_PTR CALLBACK wcx_pw_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    static wcx_pw_dlg_t *ctx;
    switch (msg) {
    case WM_INITDIALOG:
        ctx = (wcx_pw_dlg_t *)lp;
        SetDlgItemTextW(h, 200, ctx->archive);
        SetForegroundWindow(h);
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            WCHAR again[1100];
            int n = GetDlgItemTextW(h, WCX_PW_ID1, ctx->out, ctx->out_cap);
            if (ctx->confirm) {
                GetDlgItemTextW(h, WCX_PW_ID2, again, (int)(sizeof again / sizeof again[0]));
                if (wcscmp(ctx->out, again) != 0) {
                    SecureZeroMemory(again, sizeof again);
                    SecureZeroMemory(ctx->out, (size_t)ctx->out_cap * sizeof(WCHAR));
                    SetDlgItemTextW(h, WCX_PW_ID1, L"");
                    SetDlgItemTextW(h, WCX_PW_ID2, L"");
                    MessageBoxW(h, L"The two passwords differ.", L"BoltPack", MB_OK | MB_ICONWARNING);
                    return TRUE;
                }
                SecureZeroMemory(again, sizeof again);
            }
            SetDlgItemTextW(h, WCX_PW_ID1, L"");
            SetDlgItemTextW(h, WCX_PW_ID2, L"");
            if (n <= 0) { MessageBoxW(h, L"A password cannot be empty.", L"BoltPack", MB_OK | MB_ICONWARNING); return TRUE; }
            EndDialog(h, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) { SetDlgItemTextW(h, WCX_PW_ID1, L""); EndDialog(h, IDCANCEL); return TRUE; }
        break;
    }
    return FALSE;
}

#ifdef BOLTPACK_WCX_TEST_HOOK
/* A test build only (make win64-wcx-enc-test, never the shipped plugin): no window is shown.  The password is taken from the
 * environment variable BOLTPACK_WCX_TEST_PW, or the dialog is "cancelled" when it is not set; WcxTestDialogCount() says how often
 * the dialog would have been shown.  Wine in this project's test environment cannot create windows. */
static int g_wcx_test_dialogs;

__declspec(dllexport) int WINAPI WcxTestDialogCount(void) { return g_wcx_test_dialogs; }

static INT_PTR wcx_ask_password_dialog(const WCHAR *archive, int confirm, int wrong, WCHAR *out, int out_cap)
{
    DWORD n;
    (void)archive; (void)confirm; (void)wrong;
    g_wcx_test_dialogs++;
    n = GetEnvironmentVariableW(L"BOLTPACK_WCX_TEST_PW", out, (DWORD)out_cap);
    return (n > 0 && n < (DWORD)out_cap) ? IDOK : IDCANCEL;
}
#else
/* Ask for a password (twice when it is a new one).  IDOK with the UTF-16 text in out, else IDCANCEL or -1. */
static INT_PTR wcx_ask_password_dialog(const WCHAR *archive, int confirm, int wrong, WCHAR *out, int out_cap)
{
    wcx_dlg_t d;
    wcx_pw_dlg_t ctx;
    int y = 8;
    ctx.archive = archive; ctx.confirm = confirm; ctx.wrong = wrong; ctx.out = out; ctx.out_cap = out_cap;
    wcx_dlg_begin(&d, confirm ? L"BoltPack - new password" : L"BoltPack - password", 0, 0, 240, confirm ? 100 : 82);
    wcx_dlg_item(&d, WCX_STATIC, SS_LEFT, 199, 8, y, 224, 10,
                 wrong ? L"That password does not open this archive. Try again:" : (confirm ? L"Password for the new encrypted archive:"
                                                                                           : L"This archive is encrypted. Password:"));
    y += 12;
    wcx_dlg_item(&d, WCX_STATIC, SS_LEFT | SS_PATHELLIPSIS, 200, 8, y, 224, 10, L"");
    y += 14;
    wcx_dlg_item(&d, WCX_EDIT, ES_PASSWORD | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, WCX_PW_ID1, 8, y, 224, 12, L"");
    y += 16;
    if (confirm) {
        wcx_dlg_item(&d, WCX_STATIC, SS_LEFT, 203, 8, y, 224, 10, L"Again:");
        y += 11;
        wcx_dlg_item(&d, WCX_EDIT, ES_PASSWORD | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, WCX_PW_ID2, 8, y, 224, 12, L"");
        y += 16;
    }
    wcx_dlg_item(&d, WCX_BUTTON, BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, 124, y, 50, 14, L"OK");
    wcx_dlg_item(&d, WCX_BUTTON, BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL, 182, y, 50, 14, L"Cancel");
    {   /* the host's window in front, if it is one of this process's (Total Commander's); no owner otherwise */
        HWND fg = GetForegroundWindow();
        DWORD pid = 0;
        if (fg != NULL) GetWindowThreadProcessId(fg, &pid);
        if (fg != NULL && (pid != GetCurrentProcessId() || !IsWindow(fg))) fg = NULL;
        return wcx_dlg_run(&d, fg, wcx_pw_proc, (LPARAM)&ctx);
    }
}
#endif /* BOLTPACK_WCX_TEST_HOOK */

#endif /* BOLTPACK_ENCRYPTION */

#endif /* WCX_UI_H */
