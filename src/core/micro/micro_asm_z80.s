; micro_asm_z80.s -- Z80 BoltLite decoder and CRC-16/XMODEM for BoltPack Micro
; (EXPERIMENTAL). sdasz80 syntax (SDCC), plain Z80: no undocumented
; instructions and no EXX or AF', so it is safe next to interrupt handlers that
; use the shadow registers. Build the C side with -DMU_ASM_LITE_DECODE
; -DMU_ASM_CRC16 and link micro_asm_z80_glue.c.
;
; Both routines take their arguments in C globals (see the glue file), so they
; do not depend on the C calling convention, and report through _mu_a_rc.
; They save and restore IX, IY and SP; AF, BC, DE and HL are clobbered.
;
; _mu_lite_decode_core: decode exactly _mu_a_dstlen bytes from exactly
;   _mu_a_srclen bytes (the BoltLite bitstream of specification-2.0.md 3.2).
;   _mu_a_rc = 0 on success, 1 on malformed input.
;
; _mu_crc16_core: continue _mu_a_crc over _mu_a_n bytes at _mu_a_buf; the
;   result is left in _mu_a_crc. Two 256-byte tables are built on first use in
;   a 767-byte buffer (aligned at run time).
;
; Registers in the decoder: HL = input pointer, DE = output pointer, B = flag
; bits (a sentinel bit above the data, shifted out with SRL until zero).
;
; Two loops share the variables. The fast loop handles eight symbols without a
; bounds check while at least 17 input bytes and 528 output bytes are left, so
; no check could fail; the slow loop checks every symbol exactly and finishes
; the block. Both accept and reject exactly the same streams.
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .module micro_asm_z80
        .globl  _mu_lite_decode_core
        .globl  _mu_crc16_core
        .globl  _mu_a_src
        .globl  _mu_a_srclen
        .globl  _mu_a_dst
        .globl  _mu_a_dstlen
        .globl  _mu_a_rc
        .globl  _mu_a_crc
        .globl  _mu_a_buf
        .globl  _mu_a_n

        .area   _DATA
zdist:  .ds     2               ; previous match distance (0 = unset)
zdbase: .ds     2               ; start of the output
zie:    .ds     2               ; end of the input
zoe:    .ds     2               ; end of the output
zifast: .ds     2               ; the fast loop runs while ip < zifast ...
zofast: .ds     2               ; ... and op < zofast (0 disables it)
zifhi:  .ds     1               ; coarse test: ip high byte < this (0 disables it)
zofhi:  .ds     1               ; coarse test: op high byte < this (0 disables it)
zsp:    .ds     2
zmlen:  .ds     1               ; match length - 3
zslow:  .ds     1               ; 1 in the slow loop
ztpage: .ds     1               ; page of the CRC tables, 0 = not built
zpages: .ds     1
ztail:  .ds     1
ztabs:  .ds     767

        .area   _CODE

; ---------------------------------------------------------------- decoder

_mu_lite_decode_core:
        push    ix
        push    iy
        ld      (zsp),sp
        ld      hl,(_mu_a_src)          ; ie = src + srclen, ifast = ie - 16
        ld      bc,(_mu_a_srclen)
        add     hl,bc
        jp      c,err
        ld      (zie),hl
        ld      bc,#16
        or      a
        sbc     hl,bc
        jr      nc,i1
        ld      hl,#0
i1:     ld      (zifast),hl
        ld      hl,(_mu_a_dst)          ; oe = dst + dstlen, ofast = oe - 527
        ld      (zdbase),hl
        ld      bc,(_mu_a_dstlen)
        add     hl,bc
        jp      c,err
        ld      (zoe),hl
        ld      bc,#527
        or      a
        sbc     hl,bc
        jr      nc,i2
        ld      hl,#0
i2:     ld      (zofast),hl
        ld      a,h
        ld      (zofhi),a
        ld      hl,(zifast)
        ld      a,h
        ld      (zifhi),a
        ld      hl,#0
        ld      (zdist),hl
        xor     a
        ld      (zslow),a
        ld      hl,(_mu_a_src)
        ld      de,(_mu_a_dst)
        ld      b,#0
        jr      group

done:   ld      bc,(zie)                ; all input must be used
        or      a
        sbc     hl,bc
        jr      nz,err
        xor     a
        jr      fin
err:    ld      a,#1
fin:    ld      sp,(zsp)
        ld      (_mu_a_rc),a
        pop     iy
        pop     ix
        ret

; ---- fast loop: entered at a group boundary (the flag bits are used up)

group:  ld      a,(zofhi)               ; coarse test: room for 8 symbols if the high bytes say so
        cp      d
        jr      c,gexact
        jr      z,gexact
        ld      a,(zifhi)
        cp      h
        jr      c,gexact
        jr      z,gexact
        jr      fgo
gs1:    add     hl,bc                   ; not enough room: restore and go slow
        ex      de,hl
        jp      slow
gs2:    add     hl,bc
        jp      slow
gexact: ex      de,hl                   ; exact test, op < ofast ?
        ld      bc,(zofast)
        or      a
        sbc     hl,bc
        jr      nc,gs1
        add     hl,bc
        ex      de,hl
        ld      bc,(zifast)             ; ip < ifast ?
        or      a
        sbc     hl,bc
        jr      nc,gs2
        add     hl,bc
fgo:    ld      b,(hl)                  ; the flag byte; the sentinel goes in at the top
        inc     hl
        ld      a,b
        inc     a
        jp      z,fall                  ; 0xFF: eight literals
        scf
        rr      b                       ; carry = first flag bit
        jp      nc,ftoken
flit:   ld      a,(hl)                  ; literal
        ld      (de),a
        inc     hl
        inc     de
fnext:  srl     b
        jr      z,group                 ; eight symbols done
        jr      c,flit
; The fast loop's match, inline: no input or output room checks (the loop guarantees room), the
; window check is a byte compare. HL and DE move on, B is kept.
ftoken: ld      c,(hl)                  ; token
        inc     hl
        push    bc                      ; keep the flag bits (B)
        bit     7,c
        jr      nz,fmexp
        push    hl                      ; ip
        bit     6,c
        jr      nz,fmrep
        ld      a,c                     ; short: distance (tok >> 3 & 7) + 1, length (tok & 7) + 3
        rrca
        rrca
        rrca
        and     #7
        inc     a
        ld      l,a
        ld      h,#0
        ld      (zdist),hl
        ld      a,c
        and     #7
        add     a,#3
        ld      (zmlen),a
        jr      fmcopy
fmrep:  ld      hl,(zdist)
        ld      a,h
        or      l
        jp      z,err                   ; repeat before any match
        ld      a,c
        and     #0x3F
        add     a,#3
        ld      (zmlen),a
        jr      fmcopy
fmexp:  ld      a,(hl)                  ; explicit: second byte
        inc     hl
        push    hl                      ; ip
        ld      l,a
        and     #7
        add     a,#3
        ld      (zmlen),a
        ld      a,c
        and     #0x7F
        ld      h,a
        srl     h
        rr      l
        srl     h
        rr      l
        srl     h
        rr      l
        inc     hl
        ld      (zdist),hl
fmcopy: ld      b,h                     ; HL = distance
        ld      c,l
        ld      h,d
        ld      l,e
        or      a
        sbc     hl,bc                   ; source = op - distance
        jp      c,err
        ld      a,(zdbase+1)            ; source >= start of the output
        cp      h
        jr      c,fmgo
        jp      nz,err
        ld      a,(zdbase)
        cp      l
        jr      c,fmgo
        jp      nz,err
fmgo:   ld      a,(zmlen)
        ld      c,a
        ld      b,#0
        ldir
        pop     hl                      ; ip
        pop     bc                      ; flag bits
        jp      fnext

fall:   ld      bc,#8                   ; eight literals in a row
        ldir
        jp      group

; ---- slow loop: every symbol is checked, used at the end of the block

slow:   ld      a,#1
        ld      (zslow),a
        ld      b,#0
sloop:  call    opchk                   ; done when op >= oe
        jp      c,done
        jp      z,done
        srl     b
        jr      nz,shave
        call    ipchk                   ; need a flag byte: ip < ie ?
        jp      c,err
        jp      z,err
        ld      b,(hl)
        inc     hl
        scf
        rr      b
shave:  push    af                      ; the flag bit is in carry
        call    ipchk                   ; every symbol needs one more input byte
        jp      c,err
        jp      z,err
        pop     af
        jr      nc,stoken
        ld      a,(hl)                  ; literal
        ld      (de),a
        inc     hl
        inc     de
        jr      sloop
stoken: call    match
        jr      sloop

; ie - ip: carry if ie < ip, zero if equal. Keeps HL, DE and B.
ipchk:  push    de
        ld      d,h
        ld      e,l
        ld      hl,(zie)
        or      a
        sbc     hl,de
        ld      h,d
        ld      l,e
        pop     de
        ret

; oe - op: carry if oe < op, zero if equal. Keeps HL, DE and B.
opchk:  push    hl
        ld      hl,(zoe)
        or      a
        sbc     hl,de
        pop     hl
        ret

; Decode one match token at HL, copy it to DE; HL and DE move on, B is kept.
match:  ld      c,(hl)                  ; token
        inc     hl
        push    bc                      ; keep the flag bits (B)
        ld      a,c
        and     #0xC0
        jr      z,mshort
        cp      #0x40
        jr      z,mrep
        ld      a,(zslow)               ; explicit: one more input byte
        or      a
        jr      z,me1
        call    ipchk
        jp      c,err
        jp      z,err
me1:    ld      a,(hl)
        inc     hl
        push    hl                      ; ip
        ld      l,a                     ; L = low byte of the 15-bit payload
        and     #7
        ld      (zmlen),a               ; length - 3
        ld      a,c
        and     #0x7F
        ld      h,a                     ; HL = payload
        srl     h                       ; payload >> 3
        rr      l
        srl     h
        rr      l
        srl     h
        rr      l
        inc     hl                      ; distance
        jr      mcopy
mshort: push    hl                      ; ip. distance (tok >> 3 & 7) + 1, length (tok & 7) + 3
        ld      a,c
        rrca
        rrca
        rrca
        and     #7
        inc     a
        ld      l,a
        ld      h,#0
        ld      a,c
        and     #7
        ld      (zmlen),a
        jr      mcopy
mrep:   push    hl                      ; ip
        ld      hl,(zdist)
        ld      a,h
        or      l
        jp      z,err                   ; repeat before any match
        ld      a,c
        and     #0x3F
        ld      (zmlen),a
mcopy:  ld      (zdist),hl              ; HL = distance
        ld      b,h
        ld      c,l
        ld      h,d
        ld      l,e
        or      a
        sbc     hl,bc                   ; source = op - distance
        jp      c,err
        push    hl
        ld      bc,(zdbase)             ; and it must lie inside the output
        or      a
        sbc     hl,bc
        pop     hl
        jp      c,err
        ld      a,(zslow)
        or      a
        jr      z,mgo
        push    hl                      ; the match must fit: oe - op >= length
        ld      hl,(zoe)
        or      a
        sbc     hl,de
        ld      a,(zmlen)
        add     a,#3
        ld      c,a
        ld      b,#0
        or      a
        sbc     hl,bc
        pop     hl
        jp      c,err
mgo:    ld      a,(zmlen)
        add     a,#3
        ld      c,a
        ld      b,#0
        ldir
        pop     hl                      ; ip
        pop     bc                      ; flag bits
        ret

; --------------------------------------------------------------------- CRC

_mu_crc16_core:
        push    ix
        push    iy
        ld      a,(ztpage)
        or      a
        call    z,crcinit
        ld      de,(_mu_a_crc)          ; D = high byte, E = low byte
        ld      ix,(_mu_a_buf)
        ld      bc,(_mu_a_n)
        ld      a,b
        or      c
        jr      z,cdone
        push    ix                      ; the bytes up to the next page boundary first
        pop     hl
        ld      a,l
        or      a
        jr      z,cpages                ; already aligned
        neg                             ; A = bytes to the boundary (1..255)
        ld      l,a
        ld      a,b
        or      a
        jr      nz,chk                  ; n >= 256: the whole head
        ld      a,c
        cp      l
        jr      nc,chk
        ld      l,c                     ; n is shorter than the head
chk:    push    bc
        ld      a,l
        push    af                      ; the head length
        call    cslow
        pop     af
        pop     bc
        ld      l,a
        ld      a,c                     ; n = n - head
        sub     l
        ld      c,a
        jr      nc,cpages
        dec     b
cpages: ld      a,b                     ; whole pages, then the tail
        ld      (zpages),a
        ld      a,c
        ld      (ztail),a
        ld      a,b
        or      a
        jr      z,ctail
        push    ix
        pop     hl                      ; HL = data pointer, L = 0
        ld      a,(ztpage)
        ld      b,a                     ; B = table page, C = index
cby:    ld      a,(hl)
        xor     d
        ld      c,a
        ld      a,(bc)                  ; thi[index]
        xor     e
        ld      d,a
        inc     b
        ld      a,(bc)                  ; tlo[index]
        ld      e,a
        dec     b
        inc     l
        jr      nz,cby
        inc     h
        ld      a,(zpages)
        dec     a
        ld      (zpages),a
        jr      nz,cby
        push    hl
        pop     ix
ctail:  ld      a,(ztail)
        or      a
        call    nz,cslow
cdone:  ld      (_mu_a_crc),de
        pop     iy
        pop     ix
        ret

; A bytes (1..255) at IX through the tables, slower but for any alignment.
cslow:  ld      b,a
        ld      a,(ztpage)
        ld      h,a
cs1:    ld      a,0(ix)
        xor     d
        ld      l,a
        ld      a,(hl)
        xor     e
        ld      d,a
        inc     h
        ld      e,(hl)
        dec     h
        inc     ix
        djnz    cs1
        ret

; Build the two tables: thi[x], tlo[x] = CRC-16/XMODEM of the single byte x.
crcinit:
        ld      hl,#ztabs
        ld      a,l
        or      a
        jr      z,ca
        inc     h                       ; align to a 256-byte page
ca:     ld      a,h
        ld      (ztpage),a
        ld      c,#0                    ; x
cnext:  ld      d,c
        ld      e,#0                    ; DE = x << 8
        ld      b,#8
cbit:   sla     e
        rl      d
        jr      nc,cskip
        ld      a,d
        xor     #0x10
        ld      d,a
        ld      a,e
        xor     #0x21
        ld      e,a
cskip:  djnz    cbit
        ld      l,c
        ld      (hl),d                  ; thi[x]
        inc     h
        ld      (hl),e                  ; tlo[x]
        dec     h
        inc     c
        jr      nz,cnext
        ret
