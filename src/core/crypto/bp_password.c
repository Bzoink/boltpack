/*
 * bp_password.c -- password to bytes (format draft 5.1a, norm_version 1), see bp_password.h
 *
 * ANSI C (C89/C90) only.  No state, no tables beyond bp_norm1_table.h; the working buffer is allocated per
 * call (at most 4 x 1,024 code points) and wiped before it is freed.
 */

#include <stdlib.h>
#include <string.h>

#include "bp_password.h"
#include "bp_crypto.h"          /* bp_wipe */
#include "bp_norm1_table.h"

#define PW_MAX_CP   BP_PASSWORD_MAX            /* a code point is at least one byte */
#define PW_MAX_DEC  (PW_MAX_CP * BP_N1_DEC_MAX)

/* first index with key >= want in a sorted array of unsigned shorts, or n */
static unsigned bsearch_u16(const unsigned short *a, unsigned n, unsigned short want)
{
    unsigned lo = 0, hi = n;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2U;
        if (a[mid] < want) lo = mid + 1U; else hi = mid;
    }
    return lo;
}

static int dec_find(bp_uint32 cp)
{
    unsigned i;
    if (cp >= 0x10000UL) return -1;
    i = bsearch_u16(bp_n1_dec_cp, BP_N1_DEC_N, (unsigned short)cp);
    return (i < BP_N1_DEC_N && bp_n1_dec_cp[i] == cp) ? (int)i : -1;
}

static unsigned ccc_of(bp_uint32 cp)
{
    unsigned i;
    if (cp >= 0x10000UL) return 0;
    i = bsearch_u16(bp_n1_ccc_cp, BP_N1_CCC_N, (unsigned short)cp);
    return (i < BP_N1_CCC_N && bp_n1_ccc_cp[i] == cp) ? bp_n1_ccc_val[i] : 0U;
}

/* the primary composite of (first, second), or 0 */
static bp_uint32 comp_find(bp_uint32 first, bp_uint32 second)
{
    unsigned lo = 0, hi = BP_N1_COMP_N;
    if (first >= 0x10000UL || second >= 0x10000UL) return 0;
    while (lo < hi) {   /* the pairs are sorted by (first, second) */
        unsigned mid = lo + (hi - lo) / 2U;
        if (bp_n1_comp_first[mid] < first || (bp_n1_comp_first[mid] == first && bp_n1_comp_second[mid] < second)) lo = mid + 1U;
        else hi = mid;
    }
    if (lo < BP_N1_COMP_N && bp_n1_comp_first[lo] == first && bp_n1_comp_second[lo] == second) return bp_n1_comp_result[lo];
    return 0;
}

/* Canonical decomposition, canonical ordering of marks and canonical composition (the pinned subset of NFC):
 * cps[0..n) is rewritten in place into buf (capacity PW_MAX_DEC); returns the new count. */
static bp_uint32 nfc(const bp_uint32 *cps, bp_uint32 n, bp_uint32 *buf)
{
    bp_uint32 i, j, m = 0, outn;
    bp_uint32 starter = 0xFFFFFFFFUL, last_ccc = 0;
    int have_starter = 0;

    for (i = 0; i < n; i++) {
        int k = dec_find(cps[i]);
        if (k < 0) buf[m++] = cps[i];
        else {
            unsigned len = bp_n1_dec_len[k], off = bp_n1_dec_off[k], t;
            for (t = 0; t < len; t++) buf[m++] = bp_n1_dec_data[off + t];
        }
    }
    /* canonical ordering: a stable sort of every run of characters with ccc > 0 */
    i = 0;
    while (i < m) {
        if (ccc_of(buf[i]) != 0) {
            j = i;
            while (j < m && ccc_of(buf[j]) != 0) j++;
            {
                bp_uint32 a;
                for (a = i + 1; a < j; a++) {
                    bp_uint32 v = buf[a];
                    unsigned cv = ccc_of(v);
                    bp_uint32 b = a;
                    while (b > i && ccc_of(buf[b - 1]) > cv) { buf[b] = buf[b - 1]; b--; }
                    buf[b] = v;
                }
            }
            i = j;
        } else {
            i++;
        }
    }
    /* canonical composition, in place */
    outn = 0;
    for (i = 0; i < m; i++) {
        bp_uint32 c = buf[i];
        unsigned cc = ccc_of(c);
        if (have_starter && !(outn - 1U > starter && last_ccc >= cc)) {
            bp_uint32 p = comp_find(buf[starter], c);
            if (p != 0) { buf[starter] = p; continue; }
        }
        buf[outn++] = c;
        if (cc == 0) { starter = outn - 1U; have_starter = 1; last_ccc = 0; }
        else last_ccc = cc;
    }
    return outn;
}

int bp_password_bytes(const bp_uint8 *in, bp_uint32 in_len, int source, bp_uint8 *out, bp_uint32 *out_len)
{
    bp_uint32 *cps = NULL, *buf = NULL;
    bp_uint32 n = 0, i = 0, count, olen = 0;
    int too_many = 0, has_nul = 0, rc = BP_PW_OK;

    if (out == NULL || out_len == NULL || (in == NULL && in_len != 0)) return BP_PW_E_ARG;
    *out_len = 0;
    memset(out, 0, BP_PASSWORD_MAX);
    if (source == BP_PW_FROM_FILE) {
        if (in_len >= 2U && in[in_len - 2] == 0x0D && in[in_len - 1] == 0x0A) in_len -= 2U;
        else if (in_len >= 1U && in[in_len - 1] == 0x0A) in_len -= 1U;
    } else if (source != BP_PW_FROM_PROMPT) {
        return BP_PW_E_ARG;
    }
    cps = (bp_uint32 *)malloc((size_t)PW_MAX_CP * sizeof(bp_uint32));
    buf = (bp_uint32 *)malloc((size_t)PW_MAX_DEC * sizeof(bp_uint32));
    if (cps == NULL || buf == NULL) { rc = BP_PW_E_NOMEM; goto done; }

    /* strict UTF-8 over the whole input (a code point is stored only while it can matter) */
    while (i < in_len) {
        bp_uint32 x = in[i], cp, lo;
        unsigned k, j;
        if (x < 0x80U) { cp = x; k = 0; lo = 0; }
        else if (x >= 0xC2U && x <= 0xDFU) { k = 1; lo = 0x80UL; cp = x & 0x1FU; }
        else if (x >= 0xE0U && x <= 0xEFU) { k = 2; lo = 0x800UL; cp = x & 0x0FU; }
        else if (x >= 0xF0U && x <= 0xF4U) { k = 3; lo = 0x10000UL; cp = x & 0x07U; }
        else { rc = BP_PW_E_MALFORMED; goto done; }
        if (k != 0) {
            if (in_len - i <= k) { rc = BP_PW_E_MALFORMED; goto done; }
            for (j = 1; j <= k; j++) {
                if ((in[i + j] & 0xC0U) != 0x80U) { rc = BP_PW_E_MALFORMED; goto done; }
                cp = (cp << 6) | (in[i + j] & 0x3FU);
            }
            if (cp < lo || cp > 0x10FFFFUL || (cp >= 0xD800UL && cp <= 0xDFFFUL)) { rc = BP_PW_E_MALFORMED; goto done; }
        }
        if (cp == 0) has_nul = 1;
        if (n < PW_MAX_CP) cps[n] = cp; else too_many = 1;
        n++;
        i += k + 1U;
    }
    if (n == 0) { rc = BP_PW_E_EMPTY; goto done; }
    if (has_nul) { rc = BP_PW_E_NUL; goto done; }
    if (in_len > BP_PASSWORD_MAX || too_many) { rc = BP_PW_E_TOO_LONG; goto done; }

    count = nfc(cps, n, buf);
    for (i = 0; i < count; i++) {
        bp_uint32 c = buf[i];
        unsigned len = c < 0x80UL ? 1U : c < 0x800UL ? 2U : c < 0x10000UL ? 3U : 4U;
        if (olen + len > BP_PASSWORD_MAX) { rc = BP_PW_E_TOO_LONG; goto done; }
        if (len == 1U) out[olen] = (bp_uint8)c;
        else if (len == 2U) { out[olen] = (bp_uint8)(0xC0U | (c >> 6)); out[olen + 1] = (bp_uint8)(0x80U | (c & 0x3FU)); }
        else if (len == 3U) { out[olen] = (bp_uint8)(0xE0U | (c >> 12)); out[olen + 1] = (bp_uint8)(0x80U | ((c >> 6) & 0x3FU)); out[olen + 2] = (bp_uint8)(0x80U | (c & 0x3FU)); }
        else { out[olen] = (bp_uint8)(0xF0U | (c >> 18)); out[olen + 1] = (bp_uint8)(0x80U | ((c >> 12) & 0x3FU)); out[olen + 2] = (bp_uint8)(0x80U | ((c >> 6) & 0x3FU)); out[olen + 3] = (bp_uint8)(0x80U | (c & 0x3FU)); }
        olen += len;
    }
    *out_len = olen;
done:
    if (cps != NULL) { bp_wipe(cps, (bp_uint32)((size_t)PW_MAX_CP * sizeof(bp_uint32))); free(cps); }
    if (buf != NULL) { bp_wipe(buf, (bp_uint32)((size_t)PW_MAX_DEC * sizeof(bp_uint32))); free(buf); }
    if (rc != BP_PW_OK) { memset(out, 0, BP_PASSWORD_MAX); *out_len = 0; }
    return rc;
}
