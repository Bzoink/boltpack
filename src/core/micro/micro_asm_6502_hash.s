; micro_asm_6502_hash.s -- Insert consecutive BoltLite hashes on the 6502.
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .setcpu "6502"
        .include "zeropage.inc"

        .export _mu_lite_hash_6502
        .import _mu_head, incsp4

input   = ptr1
entry   = ptr2
pos     = ptr3
count   = tmp1

        .code

; cc65 fastcall: count (1..65) in A/X, first position and input on the
; software stack. Insert count triples and return the first old position.
_mu_lite_hash_6502:
        sta count
        ldy #0
        lda (sp),y
        sta pos
        iny
        lda (sp),y
        sta pos+1
        iny
        lda (sp),y
        sta input
        iny
        lda (sp),y
        sta input+1
        lda #<_mu_head
        sta entry
        jsr hash
        lda (entry),y
        pha
        lda pos
        sta (entry),y
        iny
        lda (entry),y
        pha
        lda pos+1
        sta (entry),y
        dec count
        beq done
next:   inc input
        bne :+
        inc input+1
:       inc pos
        bne :+
        inc pos+1
:       jsr hash
        lda pos
        sta (entry),y
        iny
        lda pos+1
        sta (entry),y
        dec count
        bne next
done:   pla
        tax
        pla
        jmp incsp4

; Hash = (p[0] xor ((p[1] xor (p[2] << 2)) << 2)) & 511.
; Double the hash for the 16-bit table entry. The first carry is hash
; bit 8, the second is bit 7. Together they select one of four pages.
hash:   ldy #2
        lda (input),y
        asl
        asl
        dey
        eor (input),y
        asl
        asl
        ldx #0
        bcc :+
        inx
:       dey
        eor (input),y
        asl
        tay
        txa
        rol
        adc #>_mu_head
        sta entry+1
        rts
