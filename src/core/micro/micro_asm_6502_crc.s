; micro_asm_6502_crc.s -- 6502 CRC-16/XMODEM for BoltPack Micro (EXPERIMENTAL).
; ca65 syntax, for use with cc65. Build the C side with -DMU_ASM_CRC16 and link
; micro_asm_6502_crc_glue.c. Both extractors and creators link this.
;
; _mu_crc16_core: continue _mu_a_crc over _mu_a_n bytes at _mu_a_buf; the
;   result is left in _mu_a_crc. With MU_CRC_TABLE (default) it uses two
;   256-byte tables built on first use (512 bytes of RAM); without it
;   (--asm-define MU_CRC_BITWISE) a bitwise loop needs no RAM and is several
;   times slower. It uses the cc65 runtime's zero-page scratch.
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .setcpu "6502"
        .include "zeropage.inc"

        .export _mu_crc16_core
        .import _mu_a_crc, _mu_a_buf, _mu_a_n

        .ifndef MU_CRC_BITWISE
MU_CRC_TABLE = 1
        .endif

ip      = ptr1                  ; data pointer
flags   = tmp1
mlen    = tmp3
tok     = tmp4

        .code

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
