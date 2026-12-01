; micro_asm_6502_name.s -- 6502 name check for BoltPack Micro (EXPERIMENTAL).
; ca65 syntax, for use with cc65. Build micro_crc.c with -DMU_ASM_NAME and link
; micro_asm_6502_name_glue.c. Replaces mu_name_ok (section 5.2 of the Micro
; specification): 1 to 63 bytes of well-formed UTF-8 (no overlong forms, no
; surrogates, nothing above U+10FFFF), no control characters (U+0000 to U+001F,
; U+007F), no "/" or "\", and not "." or "..".
;
; _mu_name_core: the name is _mu_a_namelen bytes at _mu_a_name. Returns A = 1,
; X = 0 if the name is acceptable, A = 0, X = 0 if not. Uses ptr1 and tmp1-tmp2.
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .setcpu "6502"
        .include "zeropage.inc"

        .export _mu_name_core
        .import _mu_a_name, _mu_a_namelen

len     = tmp1
lead    = tmp2

        ; the next byte must exist and be a continuation byte (10xxxxxx); it is left in A
        .macro nextcont failto
        cpy len
        bcs failto
        lda (ptr1),y
        iny
        tax
        and #$C0
        cmp #$80
        bne failto
        txa
        .endmacro

        .code

_mu_name_core:
        lda _mu_a_namelen+1
        bne fail
        lda _mu_a_namelen
        beq fail
        cmp #64
        bcs fail
        sta len
        lda _mu_a_name
        sta ptr1
        lda _mu_a_name+1
        sta ptr1+1
        ldy #0
        lda len
        cmp #2
        bcc one                 ; one byte: not "."
        bne loop0               ; longer than two
        lda (ptr1),y            ; two bytes: not ".."
        cmp #$2E
        bne loop0
        ldy #1
        lda (ptr1),y
        cmp #$2E
        beq fail
        bne loop0
one:    lda (ptr1),y
        cmp #$2E
        beq fail
loop0:  ldy #0
loop:   lda (ptr1),y
        bmi mb                  ; (INY would change the sign flag)
        iny
        cmp #$20
        bcc fail
        cmp #$7F
        beq fail
        cmp #$2F
        beq fail
        cmp #$5C                ; backslash
        beq fail
next:   cpy len
        bcc loop
        lda #1
        ldx #0
        rts
fail:   lda #0
        tax
        rts

mb:     iny
        sta lead
        cmp #$C2
        bcc fail                ; continuation byte, or C0 and C1 (overlong)
        cmp #$E0
        bcc m1                  ; C2..DF: one more byte
        cmp #$F0
        bcc m2                  ; E0..EF: two more
        cmp #$F5
        bcs fail
        nextcont fl1            ; F0..F4: three more
        ldx lead
        cpx #$F0
        bne m3a
        cmp #$90                ; F0 90..BF
        bcc fl1
        bcs m3c
m3a:    cpx #$F4
        bne m3c
        cmp #$90                ; F4 80..8F
        bcs fl1
m3c:    nextcont fl1
        nextcont fl1
        jmp next
fl1:    jmp fail
m1:     nextcont fl2
        jmp next
m2:     nextcont fl2
        ldx lead
        cpx #$E0
        bne m2a
        cmp #$A0                ; E0 A0..BF
        bcc fl2
        bcs m2c
m2a:    cpx #$ED
        bne m2c
        cmp #$A0                ; ED 80..9F
        bcs fl2
m2c:    nextcont fl2
        jmp next
fl2:    jmp fail
