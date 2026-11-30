/*
 * wcx_enc.h -- encrypted archives (format 8, experimental) for the Total Commander plugin.  Included by boltpack_wcx.c only in a
 * build with BOLTPACK_ENCRYPTION (make ENABLE_ENCRYPTION=1 win64-wcx / win32-wcx).  Never run in a real Total Commander: it is
 * tested under Wine with a stand-in host (test/wcx_unicode_wine.c).
 *
 *  - Where the secret comes from.  A password is asked for in the plugin's own dialog (twice for a new archive, never taken
 *    from a store then); when an archive is opened, and Total Commander has given the plugin its password-store callback
 *    (PkSetCryptCallback), the stored password is tried first, without a user interface (PK_CRYPT_LOAD_PASSWORD_NO_UI).
 *    The plugin never saves a password.  A key archive (made with "Key file" in
 *    the options) is opened with the key file named in the registry; the plugin does not ask for a key.
 *  - The password is typed text: UTF-16 to UTF-8 to bp_password_bytes (BP_PW_FROM_PROMPT), exactly as the command line treats a
 *    typed password, so an archive made here opens with the same password on the command line and the other way round.
 *  - Reading goes through the format-dispatching functions (archive_any.h); a plain archive keeps the old code path.
 *  - Writing: a new encrypted archive when Total Commander passes PK_PACK_ENCRYPT; an existing encrypted archive is appended to
 *    whatever the flag says; an existing plain archive is never encrypted (refused).  delete is not supported for encrypted
 *    archives.  Extracting one file reads and verifies the whole archive (as for plain archives), so extracting many files from a
 *    big encrypted archive is slow; the key derivation is run once per archive and process.
 *
 * The constants and the callback below are from the wcxhead.h of the Total Commander plugin SDK as far as it could be checked
 * (PK_CAPS_*, PK_PACK_ENCRYPT and the PK_CRYPT_* values from the wcxhead.rs port of that header).  Unverified against a real
 * Total Commander: the exported names PkSetCryptCallback / PkSetCryptCallbackW and the point at which Total Commander calls them.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Released under the BSD 2-Clause License
 */

#ifndef WCX_ENC_H
#define WCX_ENC_H

#include "../../core/archive_any.h"
#include "../../core/crypto/bp_password.h"
#include "../../core/crypto/bp_entropy.h"

#define PK_CAPS_ENCRYPT           512
#define PK_PACK_ENCRYPT           4
#define PK_CRYPT_LOAD_PASSWORD_NO_UI 3

typedef int (WINAPI *tPkCryptProc)(int CryptoNr, int Mode, char *ArchiveName, char *Password, int maxlen);
typedef int (WINAPI *tPkCryptProcW)(int CryptoNr, int Mode, WCHAR *ArchiveName, WCHAR *Password, int maxlen);

static tPkCryptProc  g_crypt_a;
static tPkCryptProcW g_crypt_w;
static int           g_crypt_nr;

typedef struct {
    bp_uint8   bytes[BP_PASSWORD_MAX];
    bp_uint32  len;
    int        have;
    int        kind;          /* 0 a password, 1 a key file */
} wcx_secret_t;

static void wcx_secret_wipe(wcx_secret_t *s)
{
    bp_wipe(s->bytes, (bp_uint32)sizeof s->bytes);
    s->len = 0;
    s->have = 0;
}

__declspec(dllexport)
void WINAPI PkSetCryptCallbackW(tPkCryptProcW proc, int crypto_nr, int flags)
{
    (void)flags;
    g_crypt_w = proc;
    g_crypt_nr = crypto_nr;
}

__declspec(dllexport)
void WINAPI PkSetCryptCallback(tPkCryptProc proc, int crypto_nr, int flags)
{
    (void)flags;
    g_crypt_a = proc;
    g_crypt_nr = crypto_nr;
}

/* ---- the archive's format and key kind -------------------------------------------------------------------------- */

/* The format version and, for format 8, the key header's kdf (0: a key file, 1: a password).  0 if it cannot be told. */
static int wcx_enc_peek(bp_io_t *io, int *kdf)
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

/* ---- the secret ------------------------------------------------------------------------------------------------- */

static int wcx_hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* The key file named in the settings: 32 bytes, or 64 hexadecimal digits and an optional line ending.  0 or -1. */
static int wcx_load_key_file(wcx_secret_t *sec)
{
    WCHAR path[WCX_MAX_PATH * 2];
    unsigned char raw[512];
    DWORD got = 0;
    HANDLE f;
    size_t n, i;
    int ok = 0;
    if (wcx_reg_get_string("KeyFile", path, sizeof path / sizeof path[0]) != 0 || path[0] == L'\0') return -1;
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return -1;
    if (!ReadFile(f, raw, sizeof raw, &got, NULL)) got = 0;
    CloseHandle(f);
    n = got;
    if (n == 32U) {
        memcpy(sec->bytes, raw, 32);
        ok = 1;
    } else {
        while (n > 0 && (raw[n - 1] == '\n' || raw[n - 1] == '\r' || raw[n - 1] == ' ' || raw[n - 1] == '\t')) n--;
        if (n == 64U) {
            ok = 1;
            for (i = 0; i < 32; i++) {
                int h = wcx_hexval(raw[2 * i]), l = wcx_hexval(raw[2 * i + 1]);
                if (h < 0 || l < 0) { ok = 0; break; }
                sec->bytes[i] = (bp_uint8)((h << 4) | l);
            }
        }
    }
    bp_wipe(raw, (bp_uint32)sizeof raw);
    if (!ok) { bp_wipe(sec->bytes, 32); return -1; }
    sec->len = 32;
    sec->have = 1;
    sec->kind = 1;
    return 0;
}

/* UTF-16 text typed or stored to the password bytes the archive format uses.  0, or -1 (not acceptable: empty, too long,
 * not valid text). */
static int wcx_password_from_wide(const WCHAR *w, wcx_secret_t *sec)
{
    char utf8[BP_PASSWORD_MAX * 4 + 8];
    int n;
    bp_uint32 olen = 0;
    int rc;
    if (w[0] == L'\0') return -1;
    n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w, -1, utf8, (int)sizeof utf8, NULL, NULL);
    if (n <= 1) { bp_wipe(utf8, (bp_uint32)sizeof utf8); return -1; }
    rc = bp_password_bytes((const bp_uint8 *)utf8, (bp_uint32)(n - 1), BP_PW_FROM_PROMPT, sec->bytes, &olen);
    bp_wipe(utf8, (bp_uint32)sizeof utf8);
    if (rc != BP_PW_OK) return -1;
    sec->len = olen;
    sec->have = 1;
    sec->kind = 0;
    return 0;
}

/* A password: the one Total Commander has stored for this archive if allowed (no user interface), else the dialog.
 * 0 ok; 1 cancelled; -1 not acceptable (reported to the user). */
static int wcx_get_password(const char *arc_utf8, int confirm, int wrong, int allow_stored, wcx_secret_t *sec)
{
    WCHAR name[WCX_MAX_PATH], buf[1100];
    int rc = -1;
    INT_PTR dr;
    if (wcx_utf8_to_wide(arc_utf8, name, WCX_MAX_PATH) <= 0) name[0] = L'\0';
    SecureZeroMemory(buf, sizeof buf);
    if (allow_stored && g_crypt_w != NULL) {
        if (g_crypt_w(g_crypt_nr, PK_CRYPT_LOAD_PASSWORD_NO_UI, name, buf, (int)(sizeof buf / sizeof buf[0])) == 0 && buf[0] != L'\0' &&
            wcx_password_from_wide(buf, sec) == 0) {
            SecureZeroMemory(buf, sizeof buf);
            return 0;
        }
        SecureZeroMemory(buf, sizeof buf);
    }
    if (allow_stored && g_crypt_w == NULL && g_crypt_a != NULL) {     /* an older host: the ANSI callback */
        char an[WCX_MAX_PATH], pb[1100];
        SecureZeroMemory(pb, sizeof pb);
        if (utf8_to_acp(arc_utf8, an, sizeof an) == 0 &&
            g_crypt_a(g_crypt_nr, PK_CRYPT_LOAD_PASSWORD_NO_UI, an, pb, (int)sizeof pb) == 0 && pb[0] != '\0' &&
            MultiByteToWideChar(GetACP(), 0, pb, -1, buf, (int)(sizeof buf / sizeof buf[0])) > 0 &&
            wcx_password_from_wide(buf, sec) == 0) {
            SecureZeroMemory(pb, sizeof pb);
            SecureZeroMemory(buf, sizeof buf);
            return 0;
        }
        SecureZeroMemory(pb, sizeof pb);
        SecureZeroMemory(buf, sizeof buf);
    }
    dr = wcx_ask_password_dialog(name, confirm, wrong, buf, (int)(sizeof buf / sizeof buf[0]));
    if (dr == IDOK) {
        rc = wcx_password_from_wide(buf, sec);
        if (rc != 0)
            MessageBoxW(NULL, L"That password cannot be used (it is empty, longer than 1,024 bytes, or not valid text).",
                        L"BoltPack", MB_OK | MB_ICONWARNING);
    } else {
        rc = 1;
    }
    SecureZeroMemory(buf, sizeof buf);
    return rc;
}

/* ---- reading ---------------------------------------------------------------------------------------------------- */

static bp_io_t *wcx_single_open(void *user, bp_uint16 number, int reason)
{
    (void)number;
    return reason == BP_OK ? (bp_io_t *)user : NULL;
}

static void wcx_single_close(void *user, bp_io_t *io)
{
    (void)user;
    (void)io;
}

static void wcx_single_source(bp_volume_source_t *src, bp_io_t *io)
{
    src->open = wcx_single_open;
    src->close = wcx_single_close;
    src->user = io;
}

/* Get the secret for an encrypted archive (a key file, or a password) unless there is one.  0, or a BP_ERR_*: BP_ERR_ABORTED
 * when the user cancelled, BP_ERR_PASSWORD when no usable secret could be found. */
static int wcx_enc_secret_for(wcx_secret_t *sec, const char *arc_utf8, int kdf, int wrong)
{
    int rc;
    if (sec->have) return BP_OK;
    if (kdf == 0) return wcx_load_key_file(sec) == 0 ? BP_OK : BP_ERR_PASSWORD;
    rc = wcx_get_password(arc_utf8, 0, wrong, !wrong, sec);
    return rc == 0 ? BP_OK : (rc > 0 ? BP_ERR_ABORTED : BP_ERR_PASSWORD);
}

static int wcx_do_list(wcx_secret_t *sec, const char *arc_utf8, bp_io_t *io, bp_list_fn fn, void *user)
{
    bp_volume_source_t src;
    bp_any_params_t par;
    int kdf, rc, tries = 0;
    if (wcx_enc_peek(io, &kdf) != 8) return bp_archive_list(io, fn, user);
    wcx_single_source(&src, io);
    for (;;) {
        rc = wcx_enc_secret_for(sec, arc_utf8, kdf, tries > 0);
        if (rc != BP_OK) return rc;
        memset(&par, 0, sizeof par);
        par.secret = sec->bytes;
        par.secret_len = sec->len;
        rc = bp_any_list_volumes(&src, &par, fn, user);
        if (rc == BP_ERR_PASSWORD && kdf != 0 && tries < 3) {
            wcx_secret_wipe(sec);
            tries++;
            continue;
        }
        if (rc == BP_ERR_PASSWORD) wcx_secret_wipe(sec);
        return rc;
    }
}

static int wcx_do_extract(wcx_secret_t *sec, bp_io_t *io, bp_extract_fn open_fn, bp_extract_done_status_fn done_fn, void *user)
{
    bp_volume_source_t src;
    bp_any_params_t par;
    int kdf;
    if (wcx_enc_peek(io, &kdf) != 8) return bp_archive_extract_all_ex(io, open_fn, done_fn, NULL, user);
    if (!sec->have) return BP_ERR_PASSWORD;
    wcx_single_source(&src, io);
    memset(&par, 0, sizeof par);
    par.secret = sec->bytes;
    par.secret_len = sec->len;
    return bp_any_extract_volumes(&src, &par, open_fn, done_fn, NULL, user);
}

static int wcx_do_test(wcx_secret_t *sec, bp_io_t *io)
{
    bp_volume_source_t src;
    bp_any_params_t par;
    int kdf;
    if (wcx_enc_peek(io, &kdf) != 8) return bp_archive_test(io, NULL, NULL);
    if (!sec->have) return BP_ERR_PASSWORD;
    wcx_single_source(&src, io);
    memset(&par, 0, sizeof par);
    par.secret = sec->bytes;
    par.secret_len = sec->len;
    return bp_any_test_volumes(&src, &par, NULL, NULL, NULL, NULL);
}

/* ---- writing ---------------------------------------------------------------------------------------------------- */

static bp_enc_writer_t *g_wcx_wr = NULL;
static bp_uint64 g_wcx_out_size;
static int g_wcx_out_have = 0;

static void wcx_enc_abandon(void)
{
    if (g_wcx_wr != NULL) { bp_enc_close(g_wcx_wr); g_wcx_wr = NULL; }
}

/* The secret for a new encrypted archive: the key file, or a password typed twice. 0, 1 cancelled, -1 no secret. */
static int wcx_enc_new_secret(wcx_secret_t *sec, const char *arc_utf8)
{
    if (wcx_get_encrypt_kind() == 1) return wcx_load_key_file(sec) == 0 ? 0 : -1;
    return wcx_get_password(arc_utf8, 1, 0, 0, sec);      /* always asked, twice: a password nobody typed is never used for a new archive */
}

static int wcx_enc_create(bp_io_t *io, const wcx_secret_t *sec, int method, int level)
{
    bp_enc_create_t p;
    int rc;
    memset(&p, 0, sizeof p);
    p.secret = sec->bytes;
    p.secret_len = sec->len;
    if (sec->kind == 1) {
        p.kdf = BP_KDF_NONE;
        p.aead = BP_SUITE_S2;
    } else {
        int prof = wcx_get_kdf_profile();
        p.kdf = BP_KDF_ARGON2ID;
        p.aead = BP_SUITE_S1;
        p.norm_version = BP_NORM_VERSION;
        p.lanes = 1;
        if (prof == 0) { p.m_cost_kib = 19456UL; p.t_cost = 2; }
        else if (prof == 2) { p.m_cost_kib = 262144UL; p.t_cost = 4; }
        else { p.m_cost_kib = 65536UL; p.t_cost = 3; }
    }
    rc = bp_enc_create(&g_wcx_wr, io, &p);
    if (rc == BP_OK) rc = bp_enc_set_method(g_wcx_wr, (bp_uint8)method, (bp_uint8)level);
    if (rc != BP_OK) wcx_enc_abandon();
    return rc;
}

/* Append to the staged copy of an encrypted archive: the whole set is verified first (the secret may be a password already
 * proven by the listing). */
static int wcx_enc_append(bp_io_t *io, const wcx_secret_t *sec, int method, int level)
{
    bp_enc_append_t ap;
    int rc;
    memset(&ap, 0, sizeof ap);
    ap.secret = sec->bytes;
    ap.secret_len = sec->len;
    rc = bp_enc_open_append(&g_wcx_wr, io, &ap);
    if (rc == BP_OK) rc = bp_enc_set_method(g_wcx_wr, (bp_uint8)method, (bp_uint8)level);
    if (rc != BP_OK) wcx_enc_abandon();
    return rc;
}

static int wcx_add_entry_ex(bp_archive_t *ar, const char *name, bp_uint8 type, bp_uint8 platform, bp_io_t *io, bp_uint64 size,
                            bp_uint64 mtime, bp_uint16 flags)
{
    if (g_wcx_wr == NULL) return bp_archive_add_entry_ex(ar, name, type, platform, io, size, mtime, flags);
    return bp_enc_add_entry(g_wcx_wr, name, type, platform, io, size, mtime, flags);
}
#define bp_archive_add_entry_ex wcx_add_entry_ex

static int wcx_pack_finalize(bp_archive_t *ar)
{
    int rc;
    if (g_wcx_wr == NULL) return bp_archive_finalize(ar);
    rc = bp_enc_finalize(g_wcx_wr);
    g_wcx_out_have = rc == BP_OK && bp_enc_output_size(g_wcx_wr, &g_wcx_out_size) == BP_OK;
    bp_enc_close(g_wcx_wr);
    g_wcx_wr = NULL;
    return rc;
}

#endif /* WCX_ENC_H */
