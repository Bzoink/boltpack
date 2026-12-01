/*
 * micro_z80_match_bench.c -- time the C and Z80 BoltLite match loops in ucsim.
 * The selected implementation is exercised on every possible match length.
 */
#include "micro.h"

#ifdef MATCH_ASM
extern unsigned mu_lite_match_z80(const mu_u8 *a, const mu_u8 *b, unsigned limit) __sdcccall(1);
#else
static unsigned mu_lite_match_c(const mu_u8 *a, const mu_u8 *b, unsigned limit)
{
    unsigned k;
    for (k = 0U; k < limit && a[k] == b[k]; k++) { }
    return k;
}
#endif

static mu_u8 left[80], right[80];

int main(void)
{
    volatile unsigned *sum_out = (volatile unsigned *)0xFF00;
    volatile unsigned *bad_out = (volatile unsigned *)0xFF02;
    volatile unsigned *done_out = (volatile unsigned *)0xFF04;
    unsigned i, j, sum = 0U, bad = 0U, got;
    for (i = 0U; i < 80U; i++) left[i] = right[i] = (mu_u8)(i * 13U + 7U);
    for (j = 0U; j < 66U; j++) {
        for (i = 0U; i < 400U; i++) {
            right[j] = (mu_u8)(left[j] ^ 0xFFU);
#ifdef MATCH_ASM
            got = mu_lite_match_z80(left, right, 66U);
#else
            got = mu_lite_match_c(left, right, 66U);
#endif
            if (got != j) bad++;
            sum += got;
            right[j] = left[j];
        }
    }
    *sum_out = sum;
    *bad_out = bad;
    *done_out = 0xD0E5U;
    return 0;
}
