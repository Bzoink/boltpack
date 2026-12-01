; micro_asm_6502_match.s -- 6502 BoltLite byte comparison for cc65.
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .setcpu "6502"
        .include "zeropage.inc"

        .export _mu_lite_match_6502
        .import incsp4

        .code

; cc65 fastcall: limit (0..66) in A/X, b and a on the software stack.
; Return the number of matching bytes in A/X.
_mu_lite_match_6502:
        sta tmp1
        tax
        beq done
        ldy #0
        lda (sp),y
        sta ptr2
        iny
        lda (sp),y
        sta ptr2+1
        iny
        lda (sp),y
        sta ptr1
        iny
        lda (sp),y
        sta ptr1+1
        ldy #0
loop:   lda (ptr1),y
        cmp (ptr2),y
        bne result
        iny
        cpy tmp1
        bne loop
result: tya
        ldx #0
done:   jmp incsp4
