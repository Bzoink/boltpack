; micro_asm_6502_dec.s -- 6502 BoltLite decoder for BoltPack Micro (EXPERIMENTAL).
; ca65 syntax, for use with cc65. Build the C side with -DMU_ASM_LITE_DECODE and link
; micro_asm_6502_dec_glue.c. Extract-only programs link this; creators do not need it.
;
; The routine takes its arguments in C globals (see the glue file), so it does not
; depend on the C calling convention. It uses the cc65 runtime's zero-page scratch
; (ptr1-ptr4, tmp1-tmp4, sreg) and keeps nothing between calls.
;
; _mu_lite_decode_core: decode exactly _mu_a_dstlen bytes from exactly
;   _mu_a_srclen bytes (the BoltLite bitstream of specification-2.0.md 3.2).
;   Returns A = 0, X = 0 on success, A = 1, X = 0 on malformed input.
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .setcpu "6502"
        .include "zeropage.inc"

        .export _mu_lite_decode_core
        .import _mu_a_src, _mu_a_srclen, _mu_a_dst, _mu_a_dstlen

ip      = ptr1                  ; input pointer
ie      = ptr2                  ; end of input
op      = ptr3                  ; output pointer
oe      = ptr4                  ; end of output
cp      = sreg                  ; copy source
flags   = tmp1                  ; remaining flag bits
count   = tmp2                  ; flag bits left
mlen    = tmp3                  ; match length
tok     = tmp4                  ; token / scratch

        .bss
dist:   .res 2                  ; previous match distance (0 = unset)
dbase:  .res 2                  ; start of the output buffer
ofast:  .res 2                  ; the fast loop runs while op < ofast (oe - 527) ...
ifast:  .res 2                  ; ... and ip < ifast (ie - 16); 0 disables it

        .code

; ----------------------------------------------------------------- decoder
;
; Two loops share one set of variables. The fast loop handles a whole group of
; eight symbols without any bounds check, and is used while at least 17 input
; bytes (8 symbols x 2 bytes + the flag byte) and 528 output bytes (8 x 66) are
; left, so no check could fail. It reads the flag bits with a sentinel bit
; (lsr until zero). The slow loop checks every symbol exactly and finishes the
; block. Both accept and reject exactly the same streams. Y is 0 between symbols.

        .macro incptr p
        inc p
        bne :+
        inc p+1
:
        .endmacro

        ; Add the shared literal index y to both pointers and clear it.
        .macro sync
        .local s0
        tya
        beq s0
        clc
        adc ip
        sta ip
        bcc :+
        inc ip+1
:       tya
        clc
        adc op
        sta op
        bcc :+
        inc op+1
:       ldy #0
s0:
        .endmacro

        .macro copybyte source
        lda (source),y
        sta (op),y
        iny
        .endmacro

        .macro matchsource
        sec
        lda op
        sbc dist
        sta cp
        lda op+1
        sbc dist+1
        sta cp+1
        .endmacro

        ; Decode one match token. fast = 1: no input or output room checks.
        ; The last instruction jumps to `next`.
        .macro token fast, next
        .local explicit, rep, checked, copy, copy4, copy3, copy2, copy1, tr, noroom
        lda (ip),y              ; token
        incptr ip
        tax
        bmi explicit
        and #$40
        bne rep
        txa                     ; short: distance (tok >> 3 & 7) + 1
        lsr
        lsr
        lsr
        clc
        adc #1
        sta dist
        lda #0
        sta dist+1
        txa
        and #7
        sta mlen                ; length - 3
        jmp checked
rep:    lda dist
        ora dist+1
        beq tr                  ; repeat before any match
        txa
        and #$3F
        sta mlen
        matchsource             ; the previous distance was checked
        jmp copy
explicit:
        .if fast = 0            ; explicit: one more input byte
        lda ip
        cmp ie
        lda ip+1
        sbc ie+1
        bcs tr
        .endif
        lda (ip),y
        incptr ip
        sta dist                ; low byte of the 15-bit payload
        and #7
        sta mlen                ; length - 3
        txa
        and #$7F
        lsr                     ; payload >> 3
        ror dist
        lsr
        ror dist
        lsr
        ror dist
        sta dist+1
        inc dist                ; distance = (payload >> 3) + 1
        bne checked
        inc dist+1
checked:
        matchsource             ; for a new distance, the source must be in the output
        bcc tr
        lda cp
        cmp dbase
        lda cp+1
        sbc dbase+1
        bcs copy
tr:     jmp err
copy:   lda mlen
        clc
        adc #3                  ; full length (3..66)
        sta mlen
        .if fast = 0            ; the match must fit: oe - op >= mlen
        sec
        lda oe
        sbc op
        sta tok
        lda oe+1
        sbc op+1
        bne noroom
        lda tok
        cmp mlen
        bcc tr
noroom: lda mlen
        .endif
        and #3                  ; copy the remainder first, then four per pass
        beq copy4
        cmp #2
        bcc copy1
        beq copy2
        bcs copy3
copy4:  copybyte cp
copy3:  copybyte cp             ; always copy forward for overlapping matches
copy2:  copybyte cp
copy1:  copybyte cp
        cpy mlen
        bne copy4
        tya                     ; y = length
        ldy #0
        clc
        adc op
        sta op
        bcc :+
        inc op+1
:       jmp next
        .endmacro

_mu_lite_decode_core:
        lda _mu_a_src
        sta ip
        clc
        adc _mu_a_srclen
        sta ie
        lda _mu_a_src+1
        sta ip+1
        adc _mu_a_srclen+1
        sta ie+1
        bcc :+
        jmp err
:       lda _mu_a_dst
        sta op
        sta dbase
        clc
        adc _mu_a_dstlen
        sta oe
        lda _mu_a_dst+1
        sta op+1
        sta dbase+1
        adc _mu_a_dstlen+1
        sta oe+1
        bcc :+
        jmp err
:       sec                     ; ofast = oe - 527, or 0 when that would be negative
        lda oe
        sbc #<527
        sta ofast
        lda oe+1
        sbc #>527
        sta ofast+1
        bcs :+
        lda #0
        sta ofast
        sta ofast+1
:       sec                     ; ifast = ie - 16, or 0
        lda ie
        sbc #16
        sta ifast
        lda ie+1
        sbc #0
        sta ifast+1
        bcs :+
        lda #0
        sta ifast
        sta ifast+1
:       lda #0
        sta count
        sta flags
        sta dist
        sta dist+1
        ldy #0
        jmp group

done:   lda ip                  ; all input must be used
        cmp ie
        bne err
        lda ip+1
        cmp ie+1
        bne err
        lda #0
        tax
        rts
err:    lda #1
        ldx #0
        rts
toslow: jmp slow

; ---- fast loop: entered at a group boundary (the flag bits are used up)

group:  lda op                  ; room for 8 symbols: op < ofast and ip < ifast
        cmp ofast
        lda op+1
        sbc ofast+1
        bcs toslow
        lda ip
        cmp ifast
        lda ip+1
        sbc ifast+1
        bcs toslow
fgo:    lda (ip),y              ; the flag byte; the sentinel goes in at the top
        incptr ip
        cmp #$FF
        beq fall
        sec
        ror
        sta flags               ; carry = first flag bit
        bcc ftoken
        bcs flit                ; (always)
fall:   .repeat 8               ; no flag shifts for a group of eight literals
        copybyte ip
        .endrepeat
fend:   sync
        jmp group
flit:   lda (ip),y              ; literal run: y indexes both pointers
        sta (op),y
        iny                     ; at most eight literals per group
fnext:  lsr flags
        beq fend                ; eight symbols done
        bcs flit
ftoken: sync                    ; a match: bring the pointers up to date
        token 1, fnext

; ---- slow loop: every symbol is checked, used at the end of the block

slow:   lda #0                  ; flag bits used up, counted
        sta count
loop:   lda op                  ; done when op >= oe
        cmp oe
        lda op+1
        sbc oe+1
        bcc :+
        jmp done
:       lda count
        bne have
        lda ip                  ; need a flag byte: ip < ie ?
        cmp ie
        lda ip+1
        sbc ie+1
        bcs serr
        lda (ip),y
        sta flags
        incptr ip
        lda #8
        sta count
have:   dec count
        lda ip                  ; every symbol needs one more input byte
        cmp ie
        lda ip+1
        sbc ie+1
        bcs serr
        lsr flags
        bcc stoken
        lda (ip),y              ; literal
        sta (op),y
        incptr ip
        incptr op
        jmp loop
serr:   jmp err
stoken: token 0, loop
