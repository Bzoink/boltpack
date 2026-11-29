/*
 * bp_entropy_os_win.c -- the OS random source on Windows (Vista and later): the system-preferred random number
 * generator through CNG (BCryptGenRandom).  Platform file; not strict C89.
 *
 * Copyright (C) 2026 Tony Mattsson
 * Licensed under the BSD 2-Clause License
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#include "bp_entropy.h"

int bp_entropy_os_present(void)
{
    return 1;
}

int bp_entropy_os_read(bp_uint8 *buf, bp_uint32 n)
{
    BCRYPT_ALG_HANDLE alg = NULL;
    NTSTATUS st;
    int rc = -1;

    if (n == 0) return 0;
    /* the RNG provider, opened for this call (BCRYPT_USE_SYSTEM_PREFERRED_RNG without a provider needs Windows 7) */
    st = BCryptOpenAlgorithmProvider(&alg, BCRYPT_RNG_ALGORITHM, NULL, 0);
    if (st != 0 || alg == NULL) return -1;
    st = BCryptGenRandom(alg, (PUCHAR)buf, (ULONG)n, 0);
    if (st == 0) rc = 0;
    BCryptCloseAlgorithmProvider(alg, 0);
    return rc;
}
