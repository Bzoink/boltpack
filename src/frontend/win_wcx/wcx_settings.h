/*
 * wcx_settings.h -- the plugin's settings, kept in HKEY_CURRENT_USER\Software\BoltPack (also read by boltpack-config.exe)
 *
 *   CompressionMethod  DWORD  0 stored, 1 BoltLite, 2 BoltLZ (default), 3 Fluff
 *   CompressionLevel   DWORD  0 = the codec's default; BoltLZ: 1 = fast, 2 to 9 = balanced; Fluff: 1 to 9
 *   EncryptKind        DWORD  0 = a password (asked for when packing), 1 = a key file          (encrypted archives only)
 *   KeyFile            REG_SZ path of the key file used when EncryptKind is 1                  (never a password)
 *   KdfProfile         DWORD  0 fast (19 MiB), 1 standard (64 MiB, default), 2 strong (256 MiB) (passwords only)
 *
 * Copyright (C) 2026 Tony Mattsson
 * Released under the BSD 2-Clause License
 */

#ifndef WCX_SETTINGS_H
#define WCX_SETTINGS_H

#define WCX_REG_KEY "Software\\BoltPack"

static int wcx_reg_get_dword(const char *name, DWORD *value)
{
    HKEY key;
    DWORD size = sizeof(DWORD), type = 0, v = 0;
    LONG rc;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, WCX_REG_KEY, 0, KEY_READ, &key) != ERROR_SUCCESS) return -1;
    rc = RegQueryValueExA(key, name, NULL, &type, (LPBYTE)&v, &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || type != REG_DWORD) return -1;
    *value = v;
    return 0;
}

static int wcx_reg_set_dword(const char *name, DWORD value)
{
    HKEY key;
    DWORD disposition;
    LONG rc;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, WCX_REG_KEY, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_WRITE, NULL, &key,
                        &disposition) != ERROR_SUCCESS)
        return -1;
    rc = RegSetValueExA(key, name, 0, REG_DWORD, (const BYTE *)&value, sizeof(value));
    RegCloseKey(key);
    return rc == ERROR_SUCCESS ? 0 : -1;
}

/* A path: UTF-16, so any letters survive.  cap counts WCHARs including the terminator. */
static int wcx_reg_get_string(const char *name, WCHAR *buf, DWORD cap)
{
    HKEY key;
    DWORD size = (cap - 1) * (DWORD)sizeof(WCHAR), type = 0;
    LONG rc;
    WCHAR wname[64];
    int i;
    for (i = 0; name[i] != '\0' && i < 63; i++) wname[i] = (WCHAR)(unsigned char)name[i];
    wname[i] = L'\0';
    buf[0] = L'\0';
    if (RegOpenKeyExA(HKEY_CURRENT_USER, WCX_REG_KEY, 0, KEY_READ, &key) != ERROR_SUCCESS) return -1;
    rc = RegQueryValueExW(key, wname, NULL, &type, (LPBYTE)buf, &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || type != REG_SZ) { buf[0] = L'\0'; return -1; }
    buf[size / sizeof(WCHAR) < cap ? size / sizeof(WCHAR) : cap - 1] = L'\0';
    buf[cap - 1] = L'\0';
    return 0;
}

static int wcx_reg_set_string(const char *name, const WCHAR *value)
{
    HKEY key;
    DWORD disposition;
    LONG rc;
    WCHAR wname[64];
    int i;
    for (i = 0; name[i] != '\0' && i < 63; i++) wname[i] = (WCHAR)(unsigned char)name[i];
    wname[i] = L'\0';
    if (RegCreateKeyExA(HKEY_CURRENT_USER, WCX_REG_KEY, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_WRITE, NULL, &key,
                        &disposition) != ERROR_SUCCESS)
        return -1;
    rc = RegSetValueExW(key, wname, 0, REG_SZ, (const BYTE *)value, (DWORD)((wcslen(value) + 1) * sizeof(WCHAR)));
    RegCloseKey(key);
    return rc == ERROR_SUCCESS ? 0 : -1;
}

/* 0 stored, 1 BoltLite, 2 BoltLZ (the default and the answer to anything else), 3 Fluff */
static int get_compression_method(void)
{
    DWORD v;
    if (wcx_reg_get_dword("CompressionMethod", &v) != 0 || v > 3) return 2;
    return (int)v;
}

static int set_compression_method(int method)
{
    return wcx_reg_set_dword("CompressionMethod", (DWORD)method);
}

/* 0 (the codec's default) to 9 */
static int wcx_get_level(void)
{
    DWORD v;
    if (wcx_reg_get_dword("CompressionLevel", &v) != 0 || v > 9) return 0;
    return (int)v;
}

static int wcx_set_level(int level)
{
    return wcx_reg_set_dword("CompressionLevel", (DWORD)level);
}

static int wcx_get_encrypt_kind(void)      /* 0 password, 1 key file */
{
    DWORD v;
    return (wcx_reg_get_dword("EncryptKind", &v) == 0 && v == 1) ? 1 : 0;
}

static int wcx_get_kdf_profile(void)       /* 0 fast, 1 standard, 2 strong */
{
    DWORD v;
    if (wcx_reg_get_dword("KdfProfile", &v) != 0 || v > 2) return 1;
    return (int)v;
}

#endif /* WCX_SETTINGS_H */
