/*
 * A stand-in for Total Commander, to exercise the encrypting WCX plugin under Wine: it loads the plugin DLL, optionally gives it a
 * password-store callback (PkSetCryptCallbackW) that answers with a stored password, and calls the exported functions.  When the
 * plugin asks for a password itself it gets the text of --type-file, or none (--cancel): the plugin must be the test build
 * (-DBOLTPACK_WCX_TEST_HOOK), which has no window and reads the environment variable the stand-in sets.  Used by
 * test/check_wcx_enc_wine.py.
 *
 * usage: wcx_enc_wine.exe PLUGIN [options] COMMAND args...
 *   options:  --stored-file F    the password-store callback answers with the UTF-8 text in F (no trailing newline)
 *             --type-file F      the plugin's password dialog answers with the UTF-8 text in F
 *             --cancel           the plugin's password dialog is cancelled
 *             --no-callback      do not give the plugin a password-store callback
 *             --reg-reset        delete HKCU\Software\BoltPack first
 *             --reg-method N  --reg-level N  --reg-kind N  --reg-profile N  --reg-keyfile PATH     (the plugin's settings)
 *   commands: caps | pack ARCHIVE SRCDIR FLAGS NAME... | list ARCHIVE | extract ARCHIVE OUTDIR | test ARCHIVE |
 *             delete ARCHIVE NAME...
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef struct { WCHAR *ArcName; int OpenMode; int OpenResult; WCHAR *CmtBuf; int CmtBufSize; int CmtSize; int CmtState; } open_w;
typedef struct {
    WCHAR ArcName[1024]; WCHAR FileName[1024]; int Flags; unsigned PackSize, PackSizeHigh, UnpSize, UnpSizeHigh;
    int HostOS, FileCRC, FileTime, UnpVer, Method, FileAttr; char *CmtBuf; int CmtBufSize, CmtSize, CmtState; char Reserved[1024];
} header_w;

typedef HANDLE (WINAPI *open_fn)(open_w *);
typedef int (WINAPI *header_fn)(HANDLE, header_w *);
typedef int (WINAPI *process_fn)(HANDLE, int, WCHAR *, WCHAR *);
typedef int (WINAPI *close_fn)(HANDLE);
typedef int (WINAPI *pack_fn)(WCHAR *, WCHAR *, WCHAR *, WCHAR *, int);
typedef int (WINAPI *delete_fn)(WCHAR *, WCHAR *);
typedef int (WINAPI *caps_fn)(void);
typedef int (WINAPI *crypt_fn)(int, int, WCHAR *, WCHAR *, int);
typedef void (WINAPI *setcrypt_fn)(crypt_fn, int, int);

static WCHAR g_stored[512];
static WCHAR g_typed[512];
static int g_have_stored, g_have_typed, g_cancel, g_no_cb;
static int g_stored_calls;

static int WINAPI crypt_proc(int nr, int mode, WCHAR *archive, WCHAR *password, int maxlen)
{
    (void)nr; (void)archive;
    g_stored_calls++;
    if (mode != 3 || !g_have_stored) return 22;           /* PK_CRYPT_LOAD_PASSWORD_NO_UI; E_NO_FILES */
    if ((int)wcslen(g_stored) + 1 > maxlen) return 16;
    wcscpy(password, g_stored);
    return 0;
}

static int read_utf8(const WCHAR *path, WCHAR *out, int cap)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    char buf[1600];
    DWORD got = 0;
    int n;
    if (f == INVALID_HANDLE_VALUE) return 0;
    ReadFile(f, buf, sizeof buf - 1, &got, NULL);
    CloseHandle(f);
    n = MultiByteToWideChar(CP_UTF8, 0, buf, (int)got, out, cap - 1);
    out[n > 0 ? n : 0] = L'\0';
    return n > 0;
}

static void set_dword(const WCHAR *name, DWORD v)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\BoltPack", 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE *)&v, sizeof v);
        RegCloseKey(k);
    }
}

static void multisz(const WCHAR **names, int n, WCHAR *out, size_t cap)
{
    size_t len = 0;
    int i;
    for (i = 0; i < n; i++) {
        size_t l = wcslen(names[i]) + 1;
        if (len + l + 1 > cap) break;
        memcpy(out + len, names[i], l * sizeof(WCHAR));
        len += l;
    }
    out[len] = L'\0';
}

int wmain(int argc, wchar_t **argv)
{
    HMODULE m;
    int i = 2;
    open_fn open_archive;
    header_fn read_header;
    process_fn process_file;
    close_fn close_archive;
    pack_fn pack_files;
    delete_fn delete_files;
    caps_fn caps;
    setcrypt_fn setcrypt;
    const WCHAR *cmd;
    int rc = 0;

    if (argc < 3) { fprintf(stderr, "usage: see the top of wcx_enc_wine.c\n"); return 2; }
    m = LoadLibraryW(argv[1]);
    if (m == NULL) { fprintf(stderr, "cannot load the plugin: %lu\n", GetLastError()); return 2; }
    open_archive = (open_fn)GetProcAddress(m, "OpenArchiveW");
    read_header = (header_fn)GetProcAddress(m, "ReadHeaderExW");
    process_file = (process_fn)GetProcAddress(m, "ProcessFileW");
    close_archive = (close_fn)GetProcAddress(m, "CloseArchive");
    pack_files = (pack_fn)GetProcAddress(m, "PackFilesW");
    delete_files = (delete_fn)GetProcAddress(m, "DeleteFilesW");
    caps = (caps_fn)GetProcAddress(m, "GetPackerCaps");
    setcrypt = (setcrypt_fn)GetProcAddress(m, "PkSetCryptCallbackW");
    if (!open_archive || !read_header || !process_file || !close_archive || !pack_files || !delete_files || !caps) {
        fprintf(stderr, "missing exports\n");
        return 2;
    }
    while (i < argc && wcsncmp(argv[i], L"--", 2) == 0) {
        if (wcscmp(argv[i], L"--stored-file") == 0 && i + 1 < argc) g_have_stored = read_utf8(argv[++i], g_stored, 512);
        else if (wcscmp(argv[i], L"--type-file") == 0 && i + 1 < argc) g_have_typed = read_utf8(argv[++i], g_typed, 512);
        else if (wcscmp(argv[i], L"--cancel") == 0) g_cancel = 1;
        else if (wcscmp(argv[i], L"--no-callback") == 0) g_no_cb = 1;
        else if (wcscmp(argv[i], L"--reg-reset") == 0) RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\BoltPack");
        else if (wcscmp(argv[i], L"--reg-method") == 0 && i + 1 < argc) set_dword(L"CompressionMethod", (DWORD)_wtoi(argv[++i]));
        else if (wcscmp(argv[i], L"--reg-level") == 0 && i + 1 < argc) set_dword(L"CompressionLevel", (DWORD)_wtoi(argv[++i]));
        else if (wcscmp(argv[i], L"--reg-kind") == 0 && i + 1 < argc) set_dword(L"EncryptKind", (DWORD)_wtoi(argv[++i]));
        else if (wcscmp(argv[i], L"--reg-profile") == 0 && i + 1 < argc) set_dword(L"KdfProfile", (DWORD)_wtoi(argv[++i]));
        else if (wcscmp(argv[i], L"--reg-keyfile") == 0 && i + 1 < argc) {
            HKEY k;
            i++;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\BoltPack", 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
                RegSetValueExW(k, L"KeyFile", 0, REG_SZ, (const BYTE *)argv[i], (DWORD)((wcslen(argv[i]) + 1) * sizeof(WCHAR)));
                RegCloseKey(k);
            }
        } else { fprintf(stderr, "bad option\n"); return 2; }
        i++;
    }
    if (i >= argc) { fprintf(stderr, "no command\n"); return 2; }
    cmd = argv[i++];
    if (setcrypt != NULL && !g_no_cb) setcrypt(crypt_proc, 7, 0);
    if (g_have_typed && !g_cancel) SetEnvironmentVariableW(L"BOLTPACK_WCX_TEST_PW", g_typed);

    if (wcscmp(cmd, L"caps") == 0) {
        printf("caps=%d\n", caps());
    } else if (wcscmp(cmd, L"pack") == 0 && i + 3 < argc) {
        WCHAR list[4096];
        multisz((const WCHAR **)&argv[i + 3], argc - i - 3, list, 4096);
        rc = pack_files(argv[i], NULL, argv[i + 1], list, _wtoi(argv[i + 2]));
        printf("pack rc=%d\n", rc);
    } else if (wcscmp(cmd, L"delete") == 0 && i + 1 < argc) {
        WCHAR list[4096];
        multisz((const WCHAR **)&argv[i + 1], argc - i - 1, list, 4096);
        rc = delete_files(argv[i], list);
        printf("delete rc=%d\n", rc);
    } else if ((wcscmp(cmd, L"list") == 0 || wcscmp(cmd, L"extract") == 0 || wcscmp(cmd, L"test") == 0) && i < argc) {
        open_w od;
        HANDLE a;
        header_w h;
        int op = wcscmp(cmd, L"extract") == 0 ? 2 : (wcscmp(cmd, L"test") == 0 ? 1 : 0);   /* PK_EXTRACT, PK_TEST, PK_SKIP */
        memset(&od, 0, sizeof od);
        od.ArcName = argv[i];
        od.OpenMode = 0;
        a = open_archive(&od);
        printf("open result=%d\n", od.OpenResult);
        if (a == NULL) {
            rc = od.OpenResult ? od.OpenResult : 1;
        } else {
            for (;;) {
                int r;
                memset(&h, 0, sizeof h);
                r = read_header(a, &h);
                if (r != 0) { printf("end rc=%d\n", r); break; }
                {
                    char name[2048];
                    WideCharToMultiByte(CP_UTF8, 0, h.FileName, -1, name, sizeof name, NULL, NULL);
                    printf("entry %s size=%u method=%d\n", name, h.UnpSize, h.Method);
                }
                if (op == 2) r = process_file(a, 2, argv[i + 1], NULL);
                else r = process_file(a, op == 1 ? 1 : 0, NULL, NULL);
                if (op != 0) printf("process rc=%d\n", r);
                if (op != 0 && r != 0 && r != 24) { rc = r; break; }
                if (op == 1) break;                       /* PK_TEST verifies the whole archive */
            }
            close_archive(a);
        }
    } else {
        fprintf(stderr, "bad command\n");
        return 2;
    }
    {
        caps_fn count = (caps_fn)GetProcAddress(m, "WcxTestDialogCount");
        printf("dialogs=%d stored_calls=%d\n", count != NULL ? count() : -1, g_stored_calls);
    }
    return rc == 0 ? 0 : 1;
}
