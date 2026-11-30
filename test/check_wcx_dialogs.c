/*
 * The Total Commander plugin's dialogs are built in memory (src/frontend/win_wcx/wcx_ui.h) and have never been shown: Wine in this
 * project's test environment cannot create windows.  This program replaces DialogBoxIndirectParamW, walks the template the plugin
 * builds for the options dialog and the password dialogs, and checks what can be checked without a screen: the template is well
 * formed (every item parses, the count matches), no control reaches outside the dialog, and no two controls overlap (a group box
 * and what it holds excepted; a combo box counts as its closed height, 12).  Run by make win64-wcx-dialog-test.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define WCX_MAX_PATH 260
#ifndef WCX_DIALOG_PLAIN
#define BOLTPACK_ENCRYPTION
#endif
#include "../src/core/bp_types.h"

static int failures, dialogs;

typedef struct { int x, y, cx, cy; unsigned id, cls; DWORD style; } item_t;

static INT_PTR fake(HINSTANCE h, LPCDLGTEMPLATEW t, HWND p, DLGPROC proc, LPARAM lp)
{
    const unsigned char *b = (const unsigned char *)t, *q = b;
    unsigned cdit, i, j;
    DWORD style;
    int dcx, dcy;
    item_t it[32];
    const WCHAR *title;
    (void)h; (void)p; (void)proc; (void)lp;
    memcpy(&style, q, 4);
    q += 8;
    cdit = *(const unsigned short *)q; q += 2;
    q += 4;
    dcx = *(const short *)q; q += 2;
    dcy = *(const short *)q; q += 2;
    q += 4;                                                                  /* menu, class */
    title = (const WCHAR *)q;
    q += (wcslen(title) + 1) * 2;
    if (style & DS_SETFONT) { q += 2; q += (wcslen((const WCHAR *)q) + 1) * 2; }
    printf("dialog \"%ls\": %u items, %d x %d\n", title, cdit, dcx, dcy);
    dialogs++;
    if (cdit > 32) { printf("FAIL too many items\n"); failures++; return IDCANCEL; }
    for (i = 0; i < cdit; i++) {
        const WCHAR *txt;
        while ((size_t)(q - b) % 4) q++;
        memcpy(&it[i].style, q, 4);
        q += 8;
        it[i].x = *(const short *)q; it[i].y = *(const short *)(q + 2); it[i].cx = *(const short *)(q + 4); it[i].cy = *(const short *)(q + 6);
        q += 8;
        it[i].id = *(const unsigned short *)q; q += 2;
        if (*(const unsigned short *)q != 0xFFFF) { printf("FAIL item %u: no class atom\n", i); failures++; return IDCANCEL; }
        it[i].cls = ((const unsigned short *)q)[1];
        q += 4;
        txt = (const WCHAR *)q;
        q += (wcslen(txt) + 1) * 2;
        if (*(const unsigned short *)q != 0) { printf("FAIL item %u: creation data\n", i); failures++; return IDCANCEL; }
        q += 2;
        if (it[i].cls == 0x0085) it[i].cy = 12;                              /* the closed combo box */
        if (it[i].x < 0 || it[i].y < 0 || it[i].x + it[i].cx > dcx || it[i].y + it[i].cy > dcy) {
            printf("FAIL item %u (id %u, \"%ls\") reaches outside the dialog: x %d..%d of %d, y %d..%d of %d\n", i, it[i].id, txt, it[i].x,
                   it[i].x + it[i].cx, dcx, it[i].y, it[i].y + it[i].cy, dcy);
            failures++;
        }
    }
    for (i = 0; i < cdit; i++)
        for (j = i + 1; j < cdit; j++) {
            int gi = it[i].cls == 0x0080 && (it[i].style & 0xF) == BS_GROUPBOX, gj = it[j].cls == 0x0080 && (it[j].style & 0xF) == BS_GROUPBOX;
            if (gi || gj) continue;
            if (it[i].x < it[j].x + it[j].cx && it[j].x < it[i].x + it[i].cx && it[i].y < it[j].y + it[j].cy && it[j].y < it[i].y + it[i].cy) {
                printf("FAIL items %u (id %u) and %u (id %u) overlap\n", i, it[i].id, j, it[j].id);
                failures++;
            }
        }
    return IDCANCEL;
}
#define DialogBoxIndirectParamW fake
#include "../src/frontend/win_wcx/wcx_settings.h"
#include "../src/frontend/win_wcx/wcx_ui.h"

int main(void)
{
    int want = 1;
    wcx_show_options(NULL);
#ifdef BOLTPACK_ENCRYPTION
    {
        WCHAR b[64];
        wcx_ask_password_dialog(L"c:\\x.bolt", 1, 0, b, 64);
        wcx_ask_password_dialog(L"c:\\x.bolt", 0, 1, b, 64);
        want = 3;
    }
#endif
    printf("check_wcx_dialogs: %d dialogs, %d failed\n", dialogs, failures);
    return (failures != 0 || dialogs != want) ? 1 : 0;
}
