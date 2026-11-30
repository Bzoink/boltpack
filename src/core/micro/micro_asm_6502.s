; micro_asm_6502.s -- 6502 BoltLite decoder and CRC-16/XMODEM for BoltPack Micro
; (EXPERIMENTAL). ca65 syntax, for use with cc65. Build the C side with
; -DMU_ASM_LITE_DECODE -DMU_ASM_CRC16 and link micro_asm_6502_glue.c.
;
; Both routines take their arguments in C globals (see the glue file), so they
; do not depend on the C calling convention. They use the cc65 runtime's
; zero-page scratch (ptr1-ptr4, tmp1-tmp4, sreg) and keep nothing between calls
; except the CRC tables.
;
; _mu_lite_decode_core: decode exactly _mu_a_dstlen bytes from exactly
;   _mu_a_srclen bytes (the BoltLite bitstream of specification-2.0.md 3.2).
;   Returns A = 0, X = 0 on success, A = 1, X = 0 on malformed input.
;
; _mu_crc16_core: continue _mu_a_crc over _mu_a_n bytes at _mu_a_buf; the
;   result is left in _mu_a_crc. With MU_CRC_TABLE (default) it uses two
;   256-byte tables built on first use (512 bytes of RAM); without it, a
;   bitwise loop needs no RAM and is several times slower.
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .setcpu "6502"
        .include "zeropage.inc"

        .export _mu_lite_decode_core
        .export _mu_crc16_core
        .import _mu_a_src, _mu_a_srclen, _mu_a_dst, _mu_a_dstlen
        .import _mu_a_crc, _mu_a_buf, _mu_a_n

        .ifndef MU_CRC_BITWISE
MU_CRC_TABLE = 1
        .endif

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

        .code

; ----------------------------------------------------------------- decoder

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
:
        lda _mu_a_dst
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
:
        lda #0
        sta count
        sta dist
        sta dist+1
        ldy #0
        jmp loop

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

loop:   lda op                  ; done when op >= oe
        cmp oe
        lda op+1
        sbc oe+1
        bcs done
        lda count
        bne have
        lda ip                  ; need a flag byte: ip < ie ?
        cmp ie
        lda ip+1
        sbc ie+1
        bcs err
        lda (ip),y
        sta flags
        inc ip
        bne :+
        inc ip+1
:       lda #8
        sta count
have:   dec count
        lda ip                  ; every symbol needs one more input byte
        cmp ie
        lda ip+1
        sbc ie+1
        bcs err
        lsr flags
        bcc token
literal:
        lda (ip),y
        sta (op),y
        inc ip
        bne :+
        inc ip+1
:       inc op
        bne :+
        inc op+1
:       jmp loop
token:
        lda (ip),y              ; token
        inc ip
        bne :+
        inc ip+1
:       sta tok
        and #$C0
        beq short
        cmp #$40
        beq rep
        ; explicit: 15-bit payload = (tok & $7F) << 8 | next byte
        lda ip
        cmp ie
        lda ip+1
        sbc ie+1
        bcs ta
        lda (ip),y
        inc ip
        bne :+
        inc ip+1
:       sta dist                ; low byte of the payload
        and #7
        clc
        adc #3
        sta mlen
        lda tok
        and #$7F
        sta dist+1
        lsr dist+1              ; payload >> 3
        ror dist
        lsr dist+1
        ror dist
        lsr dist+1
        ror dist
        inc dist                ; distance = (payload >> 3) + 1
        bne copy
        inc dist+1
        jmp copy
ta:     jmp err
short:  lda tok                 ; distance (tok >> 3 & 7) + 1, length (tok & 7) + 3
        lsr
        lsr
        lsr
        and #7
        clc
        adc #1
        sta dist
        lda #0
        sta dist+1
        lda tok
        and #7
        clc
        adc #3
        sta mlen
        bne copy                ; (always)
rep:    lda dist
        ora dist+1
        beq ta                  ; repeat before any match
        lda tok
        and #$3F
        clc
        adc #3
        sta mlen
copy:   sec                     ; cp = op - dist, and it must lie inside the output
        lda op
        sbc dist
        sta cp
        lda op+1
        sbc dist+1
        sta cp+1
        bcc tb
        lda cp
        cmp dbase
        lda cp+1
        sbc dbase+1
        bcc tb
        sec                     ; the match must fit: oe - op >= mlen
        lda oe
        sbc op
        sta tok
        lda oe+1
        sbc op+1
        bne room
        lda tok
        cmp mlen
        bcc tb
room:   ldx mlen
:       lda (cp),y
        sta (op),y
        iny
        dex
        bne :-
        ldy #0
        clc
        lda op
        adc mlen
        sta op
        bcc :+
        inc op+1
:       jmp loop
tb:     jmp err
; --------------------------------------------------------------------- CRC

crcl    = ptr2                  ; running CRC, low and high byte
crch    = ptr2+1
pages   = ptr3                  ; whole 256-byte pages left
rem     = ptr3+1                ; bytes in the last partial page

        .macro crcbyte
        .ifdef MU_CRC_TABLE
        lda (ip),y
        eor crch                ; index = data ^ crc high
        tax
        lda crcl
        eor thi,x
        sta crch
        lda tlo,x
        sta crcl
        .else
        lda (ip),y
        eor crch
        sta crch
        ldx #8
:       asl crcl
        rol crch
        bcc :+
        lda crch
        eor #$10
        sta crch
        lda crcl
        eor #$21
        sta crcl
:       dex
        bne :--
        .endif
        .endmacro

        .ifdef MU_CRC_TABLE
        .bss
thi:    .res 256
tlo:    .res 256
tready: .res 1
        .code

crc_init:                       ; thi/tlo[x] = CRC of the single byte x
        ldx #0
@next:  lda #0
        sta tok                 ; low byte
        stx mlen                ; high byte
        ldy #8
@bit:   asl tok
        rol mlen
        bcc @skip
        lda mlen
        eor #$10
        sta mlen
        lda tok
        eor #$21
        sta tok
@skip:  dey
        bne @bit
        lda mlen
        sta thi,x
        lda tok
        sta tlo,x
        inx
        bne @next
        lda #1
        sta tready
        rts
        .endif

_mu_crc16_core:
        .ifdef MU_CRC_TABLE
        lda tready
        bne :+
        jsr crc_init
:
        .endif
        lda _mu_a_buf
        sta ip
        lda _mu_a_buf+1
        sta ip+1
        lda _mu_a_crc
        sta crcl
        lda _mu_a_crc+1
        sta crch
        lda _mu_a_n+1
        sta pages
        lda _mu_a_n
        sta rem
        ldy #0
        lda pages
        beq @rem
@page:  crcbyte
        iny
        bne @page
        inc ip+1
        dec pages
        bne @page
@rem:   cpy rem
        beq @fin
@rb:    crcbyte
        iny
        cpy rem
        bne @rb
@fin:   lda crcl
        sta _mu_a_crc
        lda crch
        sta _mu_a_crc+1
        rts
