/*
 * pw_tool -- drives bp_password_bytes (src/core/crypto/bp_password.c) for test/check_password_c.py.
 * Reads lines "SOURCE HEX" from stdin (SOURCE p = prompt, f = file; HEX the input bytes, "-" for none) and
 * answers one line each: "OK HEX" with the password bytes, or "ERR NAME".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bp_password.h"

static unsigned hexval(int c) { return (unsigned)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10); }

int main(void)
{
    static char line[1 << 16];
    bp_uint8 out[BP_PASSWORD_MAX];
    while (fgets(line, sizeof line, stdin)) {
        char *p = line;
        int source = *p == 'f' ? BP_PW_FROM_FILE : BP_PW_FROM_PROMPT;
        bp_uint8 in[1 << 15];
        bp_uint32 n = 0, olen = 0, i;
        int rc;
        while (*p && *p != ' ') p++;
        while (*p == ' ') p++;
        if (*p != '-') {
            while (p[0] && p[1] && p[0] != '\n' && n < sizeof in) { in[n++] = (bp_uint8)(hexval(p[0]) << 4 | hexval(p[1])); p += 2; }
        }
        rc = bp_password_bytes(n ? in : NULL, n, source, out, &olen);
        if (rc == BP_PW_OK) {
            printf("OK ");
            if (olen == 0) printf("-");
            for (i = 0; i < olen; i++) printf("%02x", out[i]);
            printf("\n");
        } else {
            printf("ERR %s\n", rc == BP_PW_E_MALFORMED ? "MALFORMED" : rc == BP_PW_E_EMPTY ? "EMPTY" : rc == BP_PW_E_NUL ? "NUL" :
                   rc == BP_PW_E_TOO_LONG ? "TOO_LONG" : rc == BP_PW_E_NOMEM ? "NOMEM" : "ARG");
        }
        fflush(stdout);
    }
    return 0;
}
