/*
 * enc_cli.h -- encrypted archives (format 8) in the command-line frontends
 *
 * Included by the frontend's main.c, after the system headers and after any redefinition of fopen/open for UTF-8 paths.  Everything below exists only when the CLI is built with ENABLE_ENCRYPTION=1
 * (-DBOLTPACK_ENCRYPTION); otherwise the cli_*_volumes names are the format 7 functions themselves and a build is
 * exactly what it was.  The feature is experimental until the cryptographic review of decision D10.
 *
 * Secrets never travel on the command line: a password comes from a terminal prompt, a file, a descriptor or an
 * environment variable; a key from a key file or a descriptor.  Exit status: 1 for errors as before, 3 when the
 * archive needs a password or key (none, or a wrong one), 4 when a password or key was given for an archive that
 * is not encrypted (--allow-plaintext reads it anyway).
 *
 * The Amiga, Atari, DOS and OS/2 command lines (BP_ENC_RETRO) are the key-file-only variant: C89, no terminal prompt, no
 * password or --key-fd, no keygen (a key needs 256 bits from an operating-system source these machines lack), buffers that are
 * static because an AmigaDOS stack does not grow, and a frontend-supplied ENC_WEAK_A()/ENC_WEAK_B() (the clock; libnix's time()
 * stops a program on AmigaOS 2.x) for the entropy file's run-to-run difference.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */

#ifndef BP_ENC_CLI_H
#define BP_ENC_CLI_H

/* An option as it may be shown in a message: the name only, never what follows an '=' (a mistyped --password=SECRET would
 * otherwise be copied to the terminal or a log, as well as having been on the command line). */
static const char *cli_option_label(const char *arg, char *buf, unsigned cap)
{
    unsigned n = 0;
    while (arg[n] != '\0' && arg[n] != '=' && n + 5 < cap) { buf[n] = arg[n]; n++; }
    buf[n] = '\0';
    if (arg[n] == '=') { buf[n++] = '='; buf[n++] = '.'; buf[n++] = '.'; buf[n++] = '.'; buf[n] = '\0'; }
    return buf;
}

#if defined(__AMIGA__) || defined(__MINT__)
#define BP_ENC_RETRO 1
#endif

#ifndef BOLTPACK_ENCRYPTION

#define cli_list_volumes    bp_archive_list_volumes
#define cli_info_volumes    bp_archive_info_volumes
#define cli_extract_volumes bp_archive_extract_volumes
#define cli_test_volumes    bp_archive_test_volumes
#define cli_finalize(ar)    bp_archive_finalize(ar)
#define cli_output_size     bp_archive_output_size
#define enc_writer_abandon() ((void)0)

#else

#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#elif !defined(BP_ENC_RETRO)
#include <termios.h>
#endif
#include "../../core/archive_any.h"
#include "../../core/crypto/bp_password.h"
#include "../../core/crypto/bp_entropy.h"

/* A frontend with parallel compression defines this (before including the header) to force one thread; others have none. */
#ifndef ENC_SEQUENTIAL
#define ENC_SEQUENTIAL() ((void)0)
#endif

#ifdef BP_ENC_RETRO
#define ENC_BIGBUF static        /* an AmigaDOS stack is a few KiB and does not grow */
#if !defined(ENC_WEAK_A) || !defined(ENC_WEAK_B)
#error "a BP_ENC_RETRO frontend defines ENC_WEAK_A() and ENC_WEAK_B() before enc_cli.h"
#endif
#else
#define ENC_BIGBUF
#endif

#define EXIT_NEEDS_SECRET   3
#define EXIT_NOT_ENCRYPTED  4
#define ENC_SECRET_MAX      1024U

static const char *g_enc_password_file = NULL;
static int         g_enc_password_fd = -1;
static const char *g_enc_password_env = NULL;
static const char *g_enc_key_file = NULL;
static int         g_enc_key_fd = -1;
static int         g_enc_allow_plain = 0;
static int         g_enc_encrypt = 0;          /* --encrypt: create an encrypted archive */
static const char *g_enc_profile = "E1";       /* --kdf-profile */
static const char *g_enc_cipher = NULL;        /* --cipher: "ascon", "xchacha" or unset */
static const char *g_enc_entropy_file = NULL;  /* --entropy-file: random bytes to seed the pool with */
static int         g_enc_exit = 0;             /* 0, or the exit status the wrappers ask for */

static bp_uint8    g_enc_secret[ENC_SECRET_MAX];
static bp_uint32   g_enc_secret_len = 0;
static int         g_enc_have_secret = 0;
static int         g_enc_explicit_done = 0;    /* the options' secret has been loaded (or failed) */
static int         g_enc_explicit_failed = 0;
static int         g_enc_prompted = 0;         /* the current secret was typed (so a wrong one may be retyped) */

static void enc_forget_secret(void)
{
    bp_wipe(g_enc_secret, (bp_uint32)sizeof g_enc_secret);
    g_enc_secret_len = 0;
    g_enc_have_secret = 0;
    bp_enc_forget_keys();
}

/* Options of the encryption feature.  Returns 1 if argv[*i] was one (and advances *i), 0 if not, -1 on a bad value. */
static int enc_cli_take_option(int *i, int argc, char **argv)
{
    const char *a = argv[*i];
#ifdef BP_ENC_RETRO
    if (strcmp(a, "--password-file") == 0 || strcmp(a, "--password-fd") == 0 || strcmp(a, "--password-env") == 0 ||
        strcmp(a, "--key-fd") == 0 || strcmp(a, "--kdf-profile") == 0) {
        fprintf(stderr, "boltpack: %s is not available on this system: only key files (--key-file) are, with Ascon-AEAD128\n", a);
        return -1;
    }
#endif
    if (strcmp(a, "--allow-plaintext") == 0) { g_enc_allow_plain = 1; (*i)++; return 1; }
    if (strcmp(a, "--encrypt") == 0) { g_enc_encrypt = 1; (*i)++; return 1; }
    if (strcmp(a, "--kdf-profile") == 0 || strcmp(a, "--cipher") == 0) {
        if (*i + 1 >= argc) {
            fprintf(stderr, "boltpack: %s needs a value\n", a);
            return -1;
        }
        if (strcmp(a, "--kdf-profile") == 0) {
            const char *v = argv[*i + 1];
            if (strcmp(v, "fast") != 0 && strcmp(v, "E1") != 0 && strcmp(v, "strong") != 0) {
                fprintf(stderr, "boltpack: --kdf-profile is fast, E1 or strong\n");
                return -1;
            }
            g_enc_profile = v;
        } else {
            const char *v = argv[*i + 1];
            if (strcmp(v, "ascon") != 0 && strcmp(v, "xchacha") != 0) {
                fprintf(stderr, "boltpack: --cipher is ascon or xchacha\n");
                return -1;
            }
            g_enc_cipher = v;
        }
        *i += 2;
        return 1;
    }
    if (strcmp(a, "--entropy-file") == 0) {
        if (*i + 1 >= argc) {
            fprintf(stderr, "boltpack: --entropy-file needs a file name\n");
            return -1;
        }
        g_enc_entropy_file = argv[*i + 1];
        *i += 2;
        return 1;
    }
    if (strcmp(a, "--password-file") == 0 || strcmp(a, "--password-fd") == 0 || strcmp(a, "--password-env") == 0 ||
        strcmp(a, "--key-file") == 0 || strcmp(a, "--key-fd") == 0) {
        if (*i + 1 >= argc) {
            fprintf(stderr, "boltpack: %s needs a value\n", a);
            return -1;
        }
        if (strcmp(a, "--password-file") == 0) g_enc_password_file = argv[*i + 1];
        else if (strcmp(a, "--password-env") == 0) g_enc_password_env = argv[*i + 1];
        else if (strcmp(a, "--key-file") == 0) g_enc_key_file = argv[*i + 1];
        else {
            char *end;
            long v = strtol(argv[*i + 1], &end, 10);
            if (*end != '\0' || v < 0 || v > 1023) {
                fprintf(stderr, "boltpack: %s needs a file descriptor number\n", a);
                return -1;
            }
            if (strcmp(a, "--password-fd") == 0) g_enc_password_fd = (int)v;
            else g_enc_key_fd = (int)v;
        }
        *i += 2;
        return 1;
    }
    return 0;
}

#ifdef _WIN32
#define ENC_KEYGEN_NOTE ", inherits its folder's permissions"
#else
#define ENC_KEYGEN_NOTE ", mode 0600"
#endif

#ifdef BP_ENC_RETRO
static void usage_encryption(void)
{
    fprintf(stderr,
        "\nEncrypted archives (experimental, format 8; key file only on this system):\n"
        "  --key-file FILE        the key in FILE (32 bytes or 64 hex digits, made by 'boltpack keygen' on another system)\n"
        "  --entropy-file FILE    32 or more random bytes, to seed the generator for create and add (use a file once)\n"
        "  --encrypt              with create: make an encrypted archive (Ascon-AEAD128, BoltLZ unless -0, -1 or -F)\n"
        "  --allow-plaintext      with a key given, also read an unencrypted archive\n");
    fprintf(stderr,
        "  Passwords and keygen are not available here. Exit status 3: the archive needs a key (none or a\n"
        "  wrong one); 4: a key was given for an archive that is not encrypted. delete is not supported on\n"
        "  encrypted archives; add works.\n");
}
#else
static void usage_encryption(void)
{
    fprintf(stderr,
        "\nEncrypted archives (experimental, format 8):\n"
        "  keygen FILE      Make a new 256-bit key file (64 hex digits" ENC_KEYGEN_NOTE "; --force replaces)\n"
        "  A password or key is never given on the command line:\n"
        "  --password-file FILE   read the password from FILE (one trailing line ending is dropped)\n"
        "  --password-fd N        read the password from descriptor N\n");
    fprintf(stderr,
        "  --password-env NAME    read the password from the environment variable NAME\n"
        "  --key-file FILE        use the key in FILE (32 bytes or 64 hex digits)\n"
        "  --key-fd N             read the key from descriptor N\n"
        "  --entropy-file FILE    random bytes to seed the generator with (32 or more), for a system with no random device\n"
        "  --allow-plaintext      with a password or key given, also read an unencrypted archive\n"
        "  With none of these, an encrypted archive asks for its password on the terminal.\n");
    fprintf(stderr,
        "  create --encrypt       make an encrypted archive: with a password (from a source above, or asked\n"
        "                         for twice on a terminal) Argon2id + XChaCha20-Poly1305; with a key Ascon-AEAD128\n"
        "  --cipher ascon|xchacha with a key: the suite (xchacha allows blocks up to 16 MiB)\n"
        "  --kdf-profile fast|E1|strong   Argon2id cost: 19 MiB x2, 64 MiB x3 (default), 256 MiB x4\n");
    fprintf(stderr,
        "  Encrypted archives are stored, BoltLite, BoltLZ or Fluff (BoltLZ unless one is chosen); target\n"
        "  profiles are not available for them, add works, and delete is not supported.\n"
        "  Exit status 3: the archive needs a password or key (none or a wrong one); 4: a\n"
        "  password or key was given for an archive that is not encrypted.\n");
#ifndef BP_CRYPTO_S1
    fprintf(stderr,
        "  This build has only the key-file suite (Ascon-AEAD128): passwords and --cipher xchacha are not available.\n");
#endif
}
#endif

/* ---- the operating-system parts: files by a UTF-8 path, the environment, the terminal prompt ---------------------- */

#ifdef _WIN32

static void enc_oserr(char *msg, size_t cap)
{
    _snprintf(msg, cap, "error %lu", (unsigned long)GetLastError());
    msg[cap - 1] = '\0';
}

/* A UTF-8 path as UTF-16 (malloc'd, any length), or NULL. */
static wchar_t *enc_widen(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    wchar_t *w;
    if (n <= 0) return NULL;
    w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (w != NULL && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n) != n) { free(w); return NULL; }
    return w;
}

/* Open for reading, binary: a text-mode read would translate CRLF and stop at a 0x1A byte, which a raw key can contain. */
static int enc_open_ro(const char *path)
{
    wchar_t *w = enc_widen(path);
    int fd;
    if (w == NULL) return -1;
    fd = _wopen(w, _O_RDONLY | _O_BINARY);
    free(w);
    return fd;
}

static void enc_fd_binary(int fd) { _setmode(fd, _O_BINARY); }

/* The value of an environment variable as UTF-8 into buf (cap bytes, NUL-terminated): its length, -1 if it is not
 * set, -2 if it does not fit or is not valid UTF-16. */
static long enc_getenv(const char *name, char *buf, size_t cap)
{
    wchar_t *wn = enc_widen(name), *wv;
    DWORD n;
    long r = -1;
    int bytes;
    if (wn == NULL) return -1;
    n = GetEnvironmentVariableW(wn, NULL, 0);
    if (n == 0) { free(wn); return -1; }
    wv = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (wv != NULL && GetEnvironmentVariableW(wn, wv, n) != 0) {
        bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wv, -1, buf, (int)cap, NULL, NULL);
        r = bytes > 0 ? (long)bytes - 1L : -2L;
        bp_wipe(wv, (bp_uint32)((size_t)n * sizeof(wchar_t)));
    } else r = -2;
    free(wv);
    free(wn);
    return r;
}

static DWORD g_enc_console_mode;
static HANDLE g_enc_console_in = NULL;

/* Restore the console's echo if Ctrl+C or Ctrl+Break ends the program while a password is being typed; the default
 * handler then ends the process. */
static BOOL WINAPI enc_ctrl_handler(DWORD type)
{
    (void)type;
    if (g_enc_console_in != NULL) SetConsoleMode(g_enc_console_in, g_enc_console_mode);
    return FALSE;
}

/* Prompt on the console without echo and read the line as UTF-16, so that the password reaches the key derivation
 * as UTF-8 whatever the console's code page is; 0 with the line (no line ending) in buf, -1 if the input is not a
 * console or nothing was typed. */
static int enc_prompt(const char *prompt, char *buf, size_t cap)
{
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode, got = 0;
    static wchar_t w[2200];
    BOOL read_ok;
    int bytes, ok = 0, big = 0;
    size_t n;

    if (h == INVALID_HANDLE_VALUE || h == NULL || !GetConsoleMode(h, &mode)) return -1;
    fputs(prompt, stderr);
    fflush(stderr);
    g_enc_console_mode = mode;
    g_enc_console_in = h;
    SetConsoleCtrlHandler(enc_ctrl_handler, TRUE);
    if (!SetConsoleMode(h, mode & ~(DWORD)ENABLE_ECHO_INPUT)) {
        g_enc_console_in = NULL;
        SetConsoleCtrlHandler(enc_ctrl_handler, FALSE);
        fprintf(stderr, "\nboltpack: cannot turn off the console's echo, so the password would be shown as it is typed: not asking\n");
        return -1;
    }
    read_ok = ReadConsoleW(h, w, (DWORD)(sizeof w / sizeof w[0]) - 1U, &got, NULL);
    SetConsoleMode(h, mode);
    g_enc_console_in = NULL;
    SetConsoleCtrlHandler(enc_ctrl_handler, FALSE);
    fputs("\n", stderr);
    if (read_ok) {
        n = got;
        while (n > 0 && (w[n - 1] == L'\n' || w[n - 1] == L'\r')) n--;
        w[n] = 0;
        if (n > 0) {
            bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w, (int)n, buf, (int)cap - 1, NULL, NULL);
            if (bytes > 0 && memchr(buf, 0, (size_t)bytes) == NULL) { buf[bytes] = '\0'; ok = 1; }
            else if (bytes == 0 && GetLastError() == ERROR_INSUFFICIENT_BUFFER) big = 1;
        }
    }
    bp_wipe(w, (bp_uint32)sizeof w);
    if (!ok) buf[0] = '\0';
    return ok ? 0 : (big ? -2 : -1);
}

#else  /* POSIX */

static void enc_oserr(char *msg, size_t cap)
{
    strncpy(msg, strerror(errno), cap - 1);
    msg[cap - 1] = '\0';
}

static int enc_open_ro(const char *path)
{
#ifdef O_BINARY
    return open(path, O_RDONLY | O_BINARY);
#else
    return open(path, O_RDONLY);
#endif
}

static void enc_fd_binary(int fd) { (void)fd; }

static long enc_getenv(const char *name, char *buf, size_t cap)
{
    const char *v = getenv(name);
    size_t n;
    if (v == NULL) return -1;
    n = strlen(v);
    if (n + 1 > cap) return -2;
    memcpy(buf, v, n + 1);
    return (long)n;
}

#ifdef BP_ENC_RETRO
/* No terminal prompt: a key comes from a file. */
static int enc_prompt(const char *prompt, char *buf, size_t cap)
{
    (void)prompt; (void)buf; (void)cap;
    return -1;
}
#else
/* Prompt on the terminal without echo; returns 0 with the line (no line ending) in buf, -1 if there is no terminal or
 * nothing was typed. */
static int enc_prompt(const char *prompt, char *buf, size_t cap)
{
    int fd = open("/dev/tty", O_RDWR | O_NOCTTY);
    struct termios oldt, newt;
    size_t n = 0;
    int have_t = 0, ok = 0, big = 0;

    if (fd < 0) {
        if (!isatty(0)) return -1;
        fd = 0;
    }
    if (tcgetattr(fd, &oldt) != 0) {
        fprintf(stderr, "boltpack: cannot read the terminal settings, so the password would be shown as it is typed: not asking\n");
        if (fd != 0) close(fd);
        return -1;
    }
    newt = oldt;
    newt.c_lflag &= ~(tcflag_t)ECHO;
    if (tcsetattr(fd, TCSAFLUSH, &newt) != 0) {
        fprintf(stderr, "boltpack: cannot turn off the terminal's echo, so the password would be shown as it is typed: not asking\n");
        if (fd != 0) close(fd);
        return -1;
    }
    have_t = 1;
    if (write(fd == 0 ? 2 : fd, prompt, strlen(prompt)) < 0) { /* the terminal may be gone; reading will say so */ }
    while (n + 1 < cap) {
        char c;
        ssize_t got = read(fd, &c, 1);
        if (got <= 0) { ok = n > 0; break; }
        if (c == '\n') { ok = 1; break; }
        if (c == '\0') { n = 0; ok = 0; break; }      /* a NUL cannot be part of a password (and would cut it short later) */
        if (c != '\r') buf[n++] = c;
    }
    if (!ok && n + 1 >= cap) big = 1;      /* the line did not fit: say so, not "wrong password" */
    buf[n] = '\0';
    if (have_t) tcsetattr(fd, TCSAFLUSH, &oldt);
    if (write(fd == 0 ? 2 : fd, "\n", 1) < 0) { /* nothing to do */ }
    if (fd != 0) close(fd);
    if (!ok) bp_wipe(buf, (bp_uint32)cap);
    return ok ? 0 : (big ? -2 : -1);
}
#endif /* BP_ENC_RETRO */

#endif

/* Read a descriptor to its end into buf (cap bytes); returns the length, or -1 if it is larger or unreadable. */
static long enc_read_fd(int fd, bp_uint8 *buf, size_t cap)
{
    size_t n = 0;
    enc_fd_binary(fd);
    for (;;) {
        ssize_t got;
        if (n >= cap) {
            bp_uint8 extra;
            got = read(fd, &extra, 1);
            return got == 0 ? (long)n : -1L;
        }
        got = read(fd, buf + n, cap - n);
        if (got < 0) return -1L;
        if (got == 0) return (long)n;
        n += (size_t)got;
    }
}

static int enc_hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* A key file holds the 32 key bytes, or 64 hexadecimal digits (spaces and a line ending after them are ignored). */
static int enc_decode_key(const bp_uint8 *raw, size_t n, bp_uint8 key[32])
{
    size_t i, digits = 0;
    if (n == 32U) { memcpy(key, raw, 32); return 0; }
    while (n > 0 && (raw[n - 1] == '\n' || raw[n - 1] == '\r' || raw[n - 1] == ' ' || raw[n - 1] == '\t')) n--;
    if (n != 64U) return -1;
    for (i = 0; i < 64; i += 2) {
        int h = enc_hexval(raw[i]), l = enc_hexval(raw[i + 1]);
        if (h < 0 || l < 0) return -1;
        key[digits++] = (bp_uint8)((h << 4) | l);
    }
    return 0;
}

static void enc_set_secret(const bp_uint8 *p, bp_uint32 n)
{
    memcpy(g_enc_secret, p, n);
    g_enc_secret_len = n;
    g_enc_have_secret = 1;
}

/* Load the secret the options name, if any.  Returns 1 if there is one, 0 if none was named, -1 on an error that
 * has been reported. */
static int enc_load_explicit(void)
{
    ENC_BIGBUF bp_uint8 raw[ENC_SECRET_MAX * 4];
    ENC_BIGBUF bp_uint8 out[BP_PASSWORD_MAX];
    bp_uint32 olen = 0;
    long n;
    int sources = (g_enc_password_file != NULL) + (g_enc_password_fd >= 0) + (g_enc_password_env != NULL) +
                  (g_enc_key_file != NULL) + (g_enc_key_fd >= 0);
    int pwrc;

    if (g_enc_explicit_done) return g_enc_explicit_failed ? -1 : g_enc_have_secret;
    g_enc_explicit_done = 1;
    if (sources == 0) return 0;
    if (sources > 1) {
        fprintf(stderr, "boltpack: give one of --password-file, --password-fd, --password-env, --key-file, --key-fd\n");
        g_enc_explicit_failed = 1;
        return -1;
    }
    if (g_enc_key_file != NULL || g_enc_key_fd >= 0) {
        bp_uint8 key[32];
        if (g_enc_key_file != NULL) {
            int fd = enc_open_ro(g_enc_key_file);
            if (fd < 0) { char m[80]; enc_oserr(m, sizeof m); fprintf(stderr, "boltpack: cannot read key file %s: %s\n", g_enc_key_file, m); g_enc_explicit_failed = 1; return -1; }
            n = enc_read_fd(fd, raw, 512);
            close(fd);
        } else {
            n = enc_read_fd(g_enc_key_fd, raw, 512);
        }
        if (n < 0 || enc_decode_key(raw, (size_t)n, key) != 0) {
            fprintf(stderr, "boltpack: a key is 32 bytes or 64 hexadecimal digits\n");
            bp_wipe(raw, (bp_uint32)sizeof raw);
            g_enc_explicit_failed = 1;
            return -1;
        }
        enc_set_secret(key, 32);
        bp_wipe(key, (bp_uint32)sizeof key);
        bp_wipe(raw, (bp_uint32)sizeof raw);
        return 1;
    }
    if (g_enc_password_env != NULL) {
        char *v = (char *)raw;      /* the value, as UTF-8 */
        long vn = enc_getenv(g_enc_password_env, v, sizeof raw);
        if (vn == -1L) {
            fprintf(stderr, "boltpack: environment variable %s is not set\n", g_enc_password_env);
            g_enc_explicit_failed = 1;
            return -1;
        }
        if (vn < 0) {
            fprintf(stderr, "boltpack: the password in %s is not acceptable: longer than 1,024 bytes or not valid text\n", g_enc_password_env);
            g_enc_explicit_failed = 1;
            return -1;
        }
        pwrc = bp_password_bytes((const bp_uint8 *)v, (bp_uint32)vn, BP_PW_FROM_PROMPT, out, &olen);
    } else {
        if (g_enc_password_file != NULL) {
            int fd = enc_open_ro(g_enc_password_file);
            if (fd < 0) { char m[80]; enc_oserr(m, sizeof m); fprintf(stderr, "boltpack: cannot read password file %s: %s\n", g_enc_password_file, m); g_enc_explicit_failed = 1; return -1; }
            n = enc_read_fd(fd, raw, BP_PASSWORD_MAX + 4U);
            close(fd);
        } else {
            n = enc_read_fd(g_enc_password_fd, raw, BP_PASSWORD_MAX + 4U);
        }
        if (n < 0) {
            bp_wipe(raw, (bp_uint32)sizeof raw);
            fprintf(stderr, "boltpack: cannot read the password (unreadable, or longer than %u bytes)\n", (unsigned)BP_PASSWORD_MAX);
            g_enc_explicit_failed = 1;
            return -1;
        }
        pwrc = bp_password_bytes((const bp_uint8 *)raw, (bp_uint32)n, BP_PW_FROM_FILE, out, &olen);
    }
    bp_wipe(raw, (bp_uint32)sizeof raw);
    if (pwrc != BP_PW_OK) {
        fprintf(stderr, "boltpack: the password is not acceptable: %s\n",
                pwrc == BP_PW_E_MALFORMED ? "not valid UTF-8" : pwrc == BP_PW_E_EMPTY ? "empty" :
                pwrc == BP_PW_E_NUL ? "contains a NUL character" : pwrc == BP_PW_E_TOO_LONG ? "longer than 1,024 bytes" : "internal error");
        g_enc_explicit_failed = 1;
        return -1;
    }
    enc_set_secret(out, olen);
    bp_wipe(out, (bp_uint32)sizeof out);
    return 1;
}

/* Ask for a password (twice when `confirm`) and keep it as the secret; 0 on success, -1 if there is no terminal or the
 * password is not acceptable or the two do not match. */
static int enc_prompt_secret(int confirm)
{
    ENC_BIGBUF char line[BP_PASSWORD_MAX * 2U + 16U], again[BP_PASSWORD_MAX * 2U + 16U];
    ENC_BIGBUF bp_uint8 out[BP_PASSWORD_MAX];
    bp_uint32 olen = 0;
    int rc;

    rc = enc_prompt("Password: ", line, sizeof line);
    if (rc == -2) { fprintf(stderr, "boltpack: the password is not acceptable: longer than 1,024 bytes\n"); return -2; }
    if (rc != 0) return -1;
    if (confirm) {
        if (enc_prompt("Repeat password: ", again, sizeof again) != 0 || strcmp(line, again) != 0) {
            bp_wipe(line, (bp_uint32)sizeof line);
            bp_wipe(again, (bp_uint32)sizeof again);
            fprintf(stderr, "boltpack: the two passwords differ\n");
            return -2;
        }
        bp_wipe(again, (bp_uint32)sizeof again);
    }
    rc = bp_password_bytes((const bp_uint8 *)line, (bp_uint32)strlen(line), BP_PW_FROM_PROMPT, out, &olen);
    bp_wipe(line, (bp_uint32)sizeof line);
    if (rc != BP_PW_OK) {
        fprintf(stderr, "boltpack: the password is not acceptable: %s\n",
                rc == BP_PW_E_MALFORMED ? "not valid UTF-8" : rc == BP_PW_E_EMPTY ? "empty" :
                rc == BP_PW_E_NUL ? "contains a NUL character" : rc == BP_PW_E_TOO_LONG ? "longer than 1,024 bytes" : "internal error");
        return -2;
    }
    enc_set_secret(out, olen);
    bp_wipe(out, (bp_uint32)sizeof out);
    g_enc_prompted = 1;
    return 0;
}

static const bp_any_params_t *enc_params(void)
{
    static bp_any_params_t p;
    memset(&p, 0, sizeof p);
    p.secret = g_enc_have_secret ? g_enc_secret : NULL;
    p.secret_len = g_enc_secret_len;
    p.allow_plaintext = g_enc_allow_plain;
    return &p;
}

/* After a failed operation: say what the status means for the user and choose the exit status. */
static void enc_note_rc(int rc)
{
    if (rc == BP_ERR_PASSWORD) {
        g_enc_exit = EXIT_NEEDS_SECRET;
        if (!g_enc_have_secret) {
#ifdef BP_ENC_RETRO
            fprintf(stderr, "boltpack: this archive is encrypted: give its key with --key-file FILE\n");
#else
            fprintf(stderr, "boltpack: this archive is encrypted: give its password (--password-file, --password-fd, "
                            "--password-env, or type it when asked on a terminal) or its key (--key-file, --key-fd)\n");
#endif
        } else
            fprintf(stderr, "boltpack: that password or key does not open this archive (or its key header was altered)\n");
#ifndef BP_CRYPTO_S1
    } else if (rc == BP_ERR_UNSUPPORTED_CIPHER) {
        fprintf(stderr, "boltpack: this build has only the key-file suite (Ascon-AEAD128): an archive made with a password or with "
                        "XChaCha20-Poly1305 needs a build with ENC_S1=1 (C99)\n");
#endif
    } else if (rc == BP_ERR_NOT_ENCRYPTED) {
        g_enc_exit = EXIT_NOT_ENCRYPTED;
        fprintf(stderr, "boltpack: this archive is not encrypted, but a password or key was given; "
                        "add --allow-plaintext to read it anyway\n");
    }
}

/* Run one of the any-format operations: the secret from the options goes in from the start; when the archive turns out
 * to need one and none was given, ask for it on a terminal (up to three tries). */
/* --entropy-file FILE: random bytes mixed into the pool before anything is drawn (up to 64 KiB are read; 32 or more earn the
 * full 256 bits of credit).  It is for systems with no random-number device, and harmless elsewhere.  Refused if it has fewer than
 * 32 bytes or its first bytes show fewer than 20 different values, which no random file has.  0 if done or none was given. */
static int enc_import_entropy(void)
{
    static int done = 0;
#ifdef BP_ENC_RETRO
    static bp_uint8 buf[4096];       /* 32 bytes earn the full credit; more only widen what is mixed in */
#else
    static bp_uint8 buf[65536];
#endif
    int fd;
    size_t n = 0;
    unsigned char seen[256];
    unsigned distinct = 0, i;

    if (g_enc_entropy_file == NULL || done) return 0;
    done = 1;
    fd = enc_open_ro(g_enc_entropy_file);
    if (fd < 0) {
        char m[80];
        enc_oserr(m, sizeof m);
        fprintf(stderr, "boltpack: cannot read the entropy file %s: %s\n", g_enc_entropy_file, m);
        return -1;
    }
    enc_fd_binary(fd);
    for (;;) {
        long got = (long)read(fd, buf + n, (unsigned)(sizeof buf - n));
        if (got <= 0) break;
        n += (size_t)got;
        if (n >= sizeof buf) break;
    }
    close(fd);
    bp_wipe(seen, (bp_uint32)sizeof seen);
    for (i = 0; i < 64 && i < n; i++) if (!seen[buf[i]]) { seen[buf[i]] = 1; distinct++; }
    if (n < 32 || distinct < 20) {
        fprintf(stderr, "boltpack: the entropy file %s is not usable: it needs at least 32 random bytes (it has %lu%s)\n", g_enc_entropy_file,
                (unsigned long)n, n >= 32 ? " and they do not look random" : "");
        bp_wipe(buf, (bp_uint32)sizeof buf);
        return -1;
    }
    bp_entropy_import(buf, (bp_uint32)n);
    bp_wipe(buf, (bp_uint32)sizeof buf);
    {   /* The pool is deterministic: the same file would give the same key, salt and set ID on every run.  The process number and the
         * time earn no credit and add no strength; they only make two runs with one file differ.  A file should still be used once. */
        bp_uint8 w[8];
#ifdef BP_ENC_RETRO
        bp_write_le32(w, (bp_uint32)ENC_WEAK_A());
        bp_write_le32(w + 4, (bp_uint32)ENC_WEAK_B());
#else
        unsigned long pid =
#ifdef _WIN32
            (unsigned long)GetCurrentProcessId();
#else
            (unsigned long)getpid();
#endif
        bp_write_le32(w, (bp_uint32)pid);
        bp_write_le32(w + 4, (bp_uint32)time(NULL));
#endif
        bp_entropy_add(BP_ENT_WEAK, w, sizeof w, 0);
        bp_entropy_add_weak();
    }
    return 0;
}

static void enc_entropy_hint(int rc)
{
    if (rc == BP_ERR_ENTROPY && g_enc_entropy_file == NULL)
        fprintf(stderr, "boltpack: this system has no usable random source: give --entropy-file FILE with at least 32 random bytes "
                        "(see docs/encryption.md)\n");
}

#define ENC_RETRY(CALL)                                                           \
    {                                                                             \
        int rc_, tries_ = 0;                                                      \
        if (enc_load_explicit() < 0) { g_enc_exit = 1; return BP_ERR_INVALID_ARG; } \
        for (;;) {                                                                \
            rc_ = (CALL);                                                         \
            if (rc_ == BP_ERR_PASSWORD && (!g_enc_have_secret || g_enc_prompted) && tries_ < 3) { \
                int pr_ = enc_prompt_secret(0);                                   \
                if (pr_ == 0) { tries_++; continue; }                             \
                if (pr_ == -2) { g_enc_exit = 1; return BP_ERR_INVALID_ARG; }     \
            }                                                                     \
            if (rc_ == BP_ERR_PASSWORD || rc_ == BP_ERR_NOT_ENCRYPTED || rc_ == BP_ERR_UNSUPPORTED_CIPHER) enc_note_rc(rc_); \
            return rc_;                                                           \
        }                                                                         \
    }

static int cli_list_volumes(const bp_volume_source_t *src, bp_list_fn fn, void *user)
{
    ENC_RETRY(bp_any_list_volumes(src, enc_params(), fn, user))
}

static int cli_info_volumes(const bp_volume_source_t *src, bp_archive_info_t *info, bp_uint32 *sidecars)
{
    ENC_RETRY(bp_any_info_volumes(src, enc_params(), info, sidecars))
}

static int cli_extract_volumes(const bp_volume_source_t *src, bp_extract_fn open_fn, bp_extract_done_status_fn done_fn,
                               bp_progress_fn progress_fn, void *user)
{
    ENC_RETRY(bp_any_extract_volumes(src, enc_params(), open_fn, done_fn, progress_fn, user))
}

static int cli_test_volumes(const bp_volume_source_t *src, bp_test_fn fn, void *user, bp_progress_fn progress_fn,
                            void *progress_user)
{
    ENC_RETRY(bp_any_test_volumes(src, enc_params(), fn, user, progress_fn, progress_user))
}

/* ---- creating encrypted archives ------------------------------------------------------------------------- */

static bp_enc_writer_t *g_enc_wr = NULL;     /* the writer, while an encrypted archive is being made */

/* The checks that decide how an encrypted archive is made, before anything is touched.  Compression is limited to what
 * the writer has (stored, BoltLite, BoltLZ, Fluff); Fluff, the default on 64-bit builds, is replaced by BoltLZ unless a
 * codec was chosen (BoltLZ is faster and Ascon blocks are small).  Returns 0, or 1 after a message. */
static int enc_cli_prepare_create(char command, int interchange, int target, bp_uint8 *method, bp_uint32 *block_size,
                                  int codec_given)
{
    int key = g_enc_key_file != NULL || g_enc_key_fd >= 0;
    if (!g_enc_encrypt) {
        if (g_enc_cipher != NULL || strcmp(g_enc_profile, "E1") != 0) {
            fprintf(stderr, "boltpack: --cipher and --kdf-profile apply with --encrypt\n");
            return 1;
        }
        if (command == 'c' && (g_enc_password_file != NULL || g_enc_password_fd >= 0 || g_enc_password_env != NULL ||
                               g_enc_key_file != NULL || g_enc_key_fd >= 0)) {
            fprintf(stderr, "boltpack: a password or key was given, but create makes an encrypted archive only with --encrypt: "
                            "add --encrypt, or remove the password or key option\n");
            return 1;
        }
        return 0;
    }
    if (command != 'c') {
        fprintf(stderr, "boltpack: --encrypt applies to create (add and the reading commands notice an encrypted archive themselves)\n");
        return 1;
    }
    if (interchange || target) {
        fprintf(stderr, "boltpack: --encrypt cannot be combined with a target profile or the interchange profile\n");
        return 1;
    }
    if (*method == BP_METHOD_FLUFF && !codec_given) *method = BP_METHOD_BOLTLZ;
#ifndef BP_CRYPTO_S1
    if (!key || (g_enc_cipher != NULL && strcmp(g_enc_cipher, "xchacha") == 0)) {
#ifdef BP_ENC_RETRO
        fprintf(stderr, "boltpack: use --key-file FILE with Ascon-AEAD128; passwords and --cipher xchacha are unavailable\n");
#else
        fprintf(stderr, "boltpack: this build has only the key-file suite (Ascon-AEAD128): use --key-file or --key-fd, not a password "
                        "or --cipher xchacha (they need a build with ENC_S1=1, which needs a C99 compiler)\n");
#endif
        return 1;
    }
#endif
    if (g_enc_cipher != NULL && strcmp(g_enc_cipher, "ascon") == 0 && !key) {
        fprintf(stderr, "boltpack: a password needs --cipher xchacha (Argon2id with XChaCha20-Poly1305); Ascon is for key files\n");
        return 1;
    }
    /* the largest block the suite allows: Ascon 32 KiB, XChaCha20 16 MiB; the default is 32 KiB with a key (Ascon), 64 KiB
     * with a password */
    {
        int ascon = key && !(g_enc_cipher != NULL && strcmp(g_enc_cipher, "xchacha") == 0);
        if (*block_size == 0) *block_size = ascon ? BP_BLOCK_32K : BP_BLOCK_64K;
        if (ascon && *block_size > BP_BLOCK_32K) {
            fprintf(stderr, "boltpack: blocks of an Ascon archive are at most 32 KiB\n");
            return 1;
        }
        if (*block_size > 16777216UL) {
            fprintf(stderr, "boltpack: blocks of an encrypted archive are at most 16 MiB\n");
            return 1;
        }
    }
    return 0;
}

/* Take the secret and choose the cipher and the cost: a key file means no Argon2id and the Ascon suite (profile E2) unless
 * --cipher xchacha; a password means Argon2id with XChaCha20-Poly1305 (profile E1), the cost by --kdf-profile.  A password
 * is asked for twice on a terminal when no source was named. */
static int enc_open_writer(const bp_volume_sink_t *sink, bp_uint64 volume_size, bp_io_t *io, bp_uint32 block_size,
                           bp_uint8 method, int level)
{
    bp_enc_create_t p;
    int ex, key, rc;

    ex = enc_load_explicit();
    if (ex < 0) { g_enc_exit = 1; return BP_ERR_INVALID_ARG; }
    if (ex == 0) {
        rc = enc_prompt_secret(1);
        if (rc != 0) {
            if (rc == -1)
                fprintf(stderr, "boltpack: --encrypt needs a password or key: give --password-file, --password-fd, --password-env, "
                                "--key-file or --key-fd, or run it on a terminal to be asked\n");
            g_enc_exit = 1;
            return BP_ERR_INVALID_ARG;
        }
    }
    key = g_enc_key_file != NULL || g_enc_key_fd >= 0;
    memset(&p, 0, sizeof p);
    p.secret = g_enc_secret;
    p.secret_len = g_enc_secret_len;
    p.block_size = block_size;
    p.sink = sink;
    p.volume_size = volume_size;
    if (key) {
        p.kdf = BP_KDF_NONE;
        p.aead = (g_enc_cipher != NULL && strcmp(g_enc_cipher, "xchacha") == 0) ? BP_SUITE_S1 : BP_SUITE_S2;
    } else {
        p.kdf = BP_KDF_ARGON2ID;
        p.aead = BP_SUITE_S1;
        p.norm_version = BP_NORM_VERSION;
        p.lanes = 1;
        if (strcmp(g_enc_profile, "fast") == 0) { p.m_cost_kib = 19456UL; p.t_cost = 2; }
        else if (strcmp(g_enc_profile, "strong") == 0) { p.m_cost_kib = 262144UL; p.t_cost = 4; }
        else { p.m_cost_kib = 65536UL; p.t_cost = 3; }
    }
    if (enc_import_entropy() != 0) { g_enc_exit = 1; return BP_ERR_INVALID_ARG; }
    rc = bp_enc_create(&g_enc_wr, io, &p);
    if (rc == BP_OK) rc = bp_enc_set_method(g_enc_wr, method, (bp_uint8)level);
    if (rc != BP_OK) { bp_enc_close(g_enc_wr); g_enc_wr = NULL; enc_entropy_hint(rc); }
    return rc;
}

static void enc_writer_abandon(void)
{
    if (g_enc_wr != NULL) { bp_enc_close(g_enc_wr); g_enc_wr = NULL; }
}

static bp_uint64 g_enc_out_size;
static int       g_enc_out_have = 0;

static int cli_finalize(bp_archive_t *ar)
{
    int rc;
    if (g_enc_wr == NULL) return bp_archive_finalize(ar);
    rc = bp_enc_finalize(g_enc_wr);
    g_enc_out_have = rc == BP_OK && bp_enc_output_size(g_enc_wr, &g_enc_out_size) == BP_OK;
    bp_enc_close(g_enc_wr);
    g_enc_wr = NULL;
    return rc;
}

/* The archive's size after cli_finalize, for a frontend that truncates a file it appended to in place. */
static int cli_output_size(const bp_archive_t *ar, bp_uint64 *size)
{
    if (!g_enc_out_have) return bp_archive_output_size(ar, size);
    *size = g_enc_out_size;
    return BP_OK;
}

/* ---- appending to an encrypted archive ------------------------------------------------------------------- */

static int g_enc_codec_given = 0;        /* a compression codec was named on the command line */
static bp_uint32 g_enc_user_block = 0;  /* the block size named with -b, before the Fluff default is applied */

/* The format version of the archive in a stream (0 if it cannot be told). */
static int enc_stream_version(bp_io_t *io)
{
    bp_uint8 h[6];
    if (io->seek == NULL || io->read == NULL || io->seek(io->handle, 0, 0) != 0 || io->read(io->handle, h, 6) != 6) return 0;
    if (h[0] != BP_MAGIC_0 || h[1] != BP_MAGIC_1 || h[2] != BP_MAGIC_2 || h[3] != BP_MAGIC_3) return 0;
    return (int)bp_read_le16(h + 4);
}

/* delete with a password or key given on a plain archive: refused (status 4) unless --allow-plaintext, as for reading; an
 * encrypted archive is refused by delete itself.  0 to go on, 1 after a message. */
static int enc_delete_policy(bp_io_t *io)
{
    if (g_enc_allow_plain) return 0;
    if (g_enc_password_file == NULL && g_enc_password_fd < 0 && g_enc_password_env == NULL && g_enc_key_file == NULL && g_enc_key_fd < 0)
        return 0;
    if (enc_stream_version(io) == 8) return 0;
    g_enc_exit = EXIT_NOT_ENCRYPTED;
    fprintf(stderr, "boltpack: this archive is not encrypted, but a password or key was given; "
                    "add --allow-plaintext to change it anyway\n");
    return 1;
}

/* Is the archive in this stream an encrypted one (format 8)? */
static int archive_is_encrypted(bp_io_t *io)
{
    return enc_stream_version(io) == 8;
}

/* Look at the staged copy of the archive that add is about to extend.  An encrypted one (format 8) gets its secret (the
 * same routes and exit statuses as reading), is verified in full and opened for appending: *encrypted becomes 1 and the
 * archive context only stands in for the writer.  A plain one is left to the format 7 code, but with a password or key
 * given it is refused (exit status 4) unless --allow-plaintext: nobody should believe a plain archive is protected. */
static int enc_add_open(bp_archive_t *ar, bp_io_t *io, bp_uint8 *method, int level, int interchange,
                        int target, int *encrypted)
{
    bp_enc_append_t ap;
    int ver, ex, rc, tries = 0;

    *encrypted = 0;
    ver = enc_stream_version(io);
    if (ver != 8) {
        if (ver == BP_FORMAT7_VERSION && !g_enc_allow_plain &&
            (g_enc_password_file != NULL || g_enc_password_fd >= 0 || g_enc_password_env != NULL || g_enc_key_file != NULL || g_enc_key_fd >= 0)) {
            enc_note_rc(BP_ERR_NOT_ENCRYPTED);
            return BP_ERR_NOT_ENCRYPTED;
        }
        return BP_OK;
    }
    if (interchange || target) {
        fprintf(stderr, "boltpack: a target profile or the interchange profile cannot be used with an encrypted archive\n");
        return BP_ERR_INVALID_ARG;
    }
    if (enc_import_entropy() != 0) { g_enc_exit = 1; return BP_ERR_INVALID_ARG; }
    if (*method == BP_METHOD_FLUFF && !g_enc_codec_given) *method = BP_METHOD_BOLTLZ;
    ex = enc_load_explicit();
    if (ex < 0) { g_enc_exit = 1; return BP_ERR_INVALID_ARG; }
    for (;;) {
        memset(&ap, 0, sizeof ap);
        ap.secret = g_enc_have_secret ? g_enc_secret : NULL;
        ap.secret_len = g_enc_secret_len;
        ap.block_size = g_enc_user_block;        /* 0: the library default for the suite */
        rc = bp_enc_open_append(&g_enc_wr, io, &ap);
        if (rc == BP_ERR_PASSWORD && (!g_enc_have_secret || g_enc_prompted) && tries < 3 && enc_prompt_secret(0) == 0) {
            tries++;
            continue;
        }
        break;
    }
    if (rc == BP_ERR_PASSWORD || rc == BP_ERR_NOT_ENCRYPTED) enc_note_rc(rc);
    if (rc == BP_OK) rc = bp_enc_set_method(g_enc_wr, *method, (bp_uint8)level);
    if (rc != BP_OK) {
        if (g_enc_wr != NULL) { bp_enc_close(g_enc_wr); g_enc_wr = NULL; }
        return rc;
    }
    memset(ar, 0, sizeof *ar);
    ar->method = *method;
    ar->block_size = g_enc_user_block;
    ENC_SEQUENTIAL();                              /* the encrypted writer is sequential */
    *encrypted = 1;
    return BP_OK;
}

/* add_job and its helpers call bp_archive_add_entry_ex; while an encrypted archive is being made the entry goes to the
 * encrypted writer, and the archive context keeps the list the summary and the verbose lines read. */
static int cli_add_entry_ex(bp_archive_t *ar, const char *name, bp_uint8 type, bp_uint8 platform, bp_io_t *io,
                            bp_uint64 size, bp_uint64 mtime, bp_uint16 flags)
{
    int rc;
    bp_uint64 orig, stored;
    bp_entry_t *e;

    if (g_enc_wr == NULL) return bp_archive_add_entry_ex(ar, name, type, platform, io, size, mtime, flags);
    rc = bp_enc_add_entry(g_enc_wr, name, type, platform, io, size, mtime, flags);
    if (rc != BP_OK) { enc_entropy_hint(rc); return rc; }
    if (ar->entries_written >= ar->entry_list_cap) {
        bp_uint32 cap = ar->entry_list_cap ? ar->entry_list_cap * 2U : 64U;
        bp_entry_t *n = (bp_entry_t *)realloc(ar->entry_list, (size_t)cap * sizeof(bp_entry_t));
        if (n == NULL) return BP_ERR_NOMEM;
        ar->entry_list = n;
        ar->entry_list_cap = cap;
    }
    (void)bp_enc_last_entry(g_enc_wr, &orig, &stored);
    e = &ar->entry_list[ar->entries_written];
    memset(e, 0, sizeof *e);
    {   /* the frontends that read a source twice compare this with their own CRC (as the format 7 writer's entry has it) */
        bp_uint32 c32 = 0;
        if (bp_enc_last_crc(g_enc_wr, &c32) == BP_OK) { e->checksum_type = BP_CKSUM_CRC32; e->checksum = c32; }
    }
    e->entry_type = type;
    e->original_size = orig;
    e->compressed_size = stored;
    e->method = ar->method;
    ar->entries_written++;
    return BP_OK;
}
#define bp_archive_add_entry_ex cli_add_entry_ex

#ifndef BP_ENC_RETRO
/* boltpack keygen FILE: a new 256-bit key as 64 hexadecimal digits and a line ending, mode 0600, from the operating
 * system's random source; an existing file is replaced only with --force. */
static int cmd_keygen(const char *path, int force)
{
    bp_uint8 key[32];
    char text[80];
#ifndef _WIN32
    int fd;
#endif
    int i;
    const char *hex = "0123456789abcdef";

    if (enc_import_entropy() != 0) return 1;
    if (bp_random_secret(key, 32) != BP_CRYPTO_OK) {
        fprintf(stderr, "boltpack: no strong random source is available on this system; cannot make a key%s\n",
                g_enc_entropy_file == NULL ? " (give --entropy-file FILE with at least 32 random bytes, see docs/encryption.md)" : "");
        return 1;
    }
    for (i = 0; i < 32; i++) { text[2 * i] = hex[key[i] >> 4]; text[2 * i + 1] = hex[key[i] & 15]; }
    text[64] = '\n';
#ifdef _WIN32
    {   /* binary, so the file is the same 65 bytes as the one made on Linux; no mode 0600 here, the file inherits the
         * ACL of its directory.  With --force the new key is written to FILE.new<pid> and moved over the old one only after it
         * was written and closed, so a failure leaves the old key (the only secret protecting its archives) where it was. */
        char tmp[4096];
        const char *target = path;
        wchar_t *wp, *wt = NULL;
        HANDLE h;
        DWORD wrote = 0;
        int ok;
        if (force) {
            if (strlen(path) + 24 > sizeof tmp) {
                fprintf(stderr, "boltpack: the key file name is too long\n");
                bp_wipe(key, (bp_uint32)sizeof key);
                bp_wipe(text, (bp_uint32)sizeof text);
                return 1;
            }
            sprintf(tmp, "%s.new%lu", path, (unsigned long)GetCurrentProcessId());
            target = tmp;
        }
        wp = enc_widen(path);
        wt = force ? enc_widen(tmp) : NULL;
        h = (wp == NULL || (force && wt == NULL)) ? INVALID_HANDLE_VALUE
                       : CreateFileW(force ? wt : wp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            DWORD e = GetLastError();
            fprintf(stderr, "boltpack: cannot create %s: error %lu%s\n", target, (unsigned long)e,
                    (!force && (e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS)) ? " (use --force to replace it)" : "");
            free(wp);
            free(wt);
            bp_wipe(key, (bp_uint32)sizeof key);
            bp_wipe(text, (bp_uint32)sizeof text);
            return 1;
        }
        ok = WriteFile(h, text, 65, &wrote, NULL) && wrote == 65;
        ok = CloseHandle(h) && ok;
        if (ok && force) ok = MoveFileExW(wt, wp, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!ok) {
            fprintf(stderr, "boltpack: cannot write %s: error %lu\n", path, (unsigned long)GetLastError());
            DeleteFileW(force ? wt : wp);      /* only the file this run created, never the old key */
            free(wp);
            free(wt);
            bp_wipe(key, (bp_uint32)sizeof key);
            bp_wipe(text, (bp_uint32)sizeof text);
            return 1;
        }
        free(wp);
        free(wt);
    }
#else
    {   /* Always a new file with mode 0600: with --force it is written beside the old one and renamed over it, so an old file's
         * wider permissions are not inherited and a failed write leaves the old key where it was. */
        char tmp[4096];
        const char *target = path;
        if (force) {
            if (strlen(path) + 24 > sizeof tmp) {
                fprintf(stderr, "boltpack: the key file name is too long\n");
                bp_wipe(key, (bp_uint32)sizeof key);
                bp_wipe(text, (bp_uint32)sizeof text);
                return 1;
            }
            sprintf(tmp, "%s.new%lu", path, (unsigned long)getpid());
            target = tmp;
        }
        fd = open(target, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (fd < 0) {
            fprintf(stderr, "boltpack: cannot create %s: %s%s\n", target, strerror(errno), errno == EEXIST && !force ? " (use --force to replace it)" : "");
            bp_wipe(key, (bp_uint32)sizeof key);
            bp_wipe(text, (bp_uint32)sizeof text);
            return 1;
        }
        {
            int wr_ok = write(fd, text, 65) == 65;
            int cl_ok = close(fd) == 0;         /* always closed, also after a failed write */
            if (!(wr_ok && cl_ok && (!force || rename(tmp, path) == 0))) {
                fprintf(stderr, "boltpack: cannot write %s: %s\n", path, strerror(errno));
                unlink(target);
                bp_wipe(key, (bp_uint32)sizeof key);
                bp_wipe(text, (bp_uint32)sizeof text);
                return 1;
            }
        }
    }
#endif
    bp_wipe(key, (bp_uint32)sizeof key);
    bp_wipe(text, (bp_uint32)sizeof text);
    printf("wrote a new key to %s; whoever has it can read the archives it protects, and without it they cannot be opened\n", path);
    return 0;
}

#endif /* BP_ENC_RETRO */
#endif /* BOLTPACK_ENCRYPTION */
#endif /* BP_ENC_CLI_H */
