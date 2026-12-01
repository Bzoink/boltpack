; micro_asm_6502_match.s -- 6502 BoltLite byte-match loop for cc65.
; This replaces the inner C byte-comparison loops in micro_enc.c. The search
; setup and bitstream generation remain in C; the hot compare loop uses the
; 6502's indexed-indirect reads directly and returns a match length in 0..66.
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .setcpu "6502"
        .include "zeropage.inc"

        .export _mu_lite_match_core
        .import _mu_a_match_a, _mu_a_match_b, _mu_a_match_n, _mu_a_match_result

ap      = ptr1
bp      = ptr2
limit   = tmp1

        .code

_mu_lite_match_core:
        lda _mu_a_match_a
        sta ap
        lda _mu_a_match_a+1
        sta ap+1
        lda _mu_a_match_b
        sta bp
        lda _mu_a_match_b+1
        sta bp+1
        lda _mu_a_match_n
        sta limit
        ldy #0
@loop:  cpy limit
        beq @done
        lda (ap),y
        cmp (bp),y
        bne @done
        iny
        bne @loop             ; limit is at most 66, so Y cannot wrap
@done:  sty _mu_a_match_result
        lda #0
        sta _mu_a_match_result+1
        rts
