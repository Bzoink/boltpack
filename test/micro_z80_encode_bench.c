/*
 * micro_z80_encode_bench.c -- time a full BoltLite block encode in ucsim.
 */
#include "micro.h"

static mu_u8 input[8192], output[8192];

mu_u16 mu_crc16(mu_u16 crc, const mu_u8 *buf, unsigned n)
{ (void)buf; (void)n; return crc; }
int mu_path_ok(const mu_u8 *name, unsigned len)
{ (void)name; (void)len; return 1; }
int mu_dst_write(const mu_u8 *buf, unsigned n)
{ (void)buf; (void)n; return 0; }
unsigned mu_src_read(mu_u8 *buf, unsigned n)
{ (void)buf; (void)n; return 0U; }

int main(void)
{
    static const char text[] = "The quick brown fox jumps over the lazy dog. BoltPack Micro stores files in compact blocks. ";
    volatile unsigned *len_out = (volatile unsigned *)0xFF00;
    volatile unsigned *hash_out = (volatile unsigned *)0xFF02;
    volatile unsigned *done_out = (volatile unsigned *)0xFF04;
    unsigned i, n, hash = 0U;
    for (i = 0U; i < 8192U; i++) input[i] = (mu_u8)text[i % (sizeof text - 1U)];
    n = mu_lite_encode(input, 8192U, output);
    for (i = 0U; i < n; i++) hash = (hash * 33U) ^ output[i];
    *len_out = n;
    *hash_out = hash;
    *done_out = 0xD0E5U;
    return 0;
}
