; micro_asm_z80_crc.s -- Z80 CRC-16/XMODEM for BoltPack Micro (EXPERIMENTAL).
; sdasz80 syntax (SDCC), plain Z80 (no undocumented instructions, no EXX or AF'). Build the C
; side with -DMU_ASM_CRC16 and link micro_asm_z80_crc_glue.c. Extractors and creators link it.
;
; _mu_crc16_core: continue _mu_a_crc over _mu_a_n bytes at _mu_a_buf; the result is left in
;   _mu_a_crc. Two 256-byte tables are built on first use in a 767-byte buffer (aligned at
;   run time). Whole 256-byte pages run with the data pointer in HL; the head and tail of a
;   buffer use an indexed loop. IX, IY are saved; AF, BC, DE and HL are clobbered.
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .module micro_asm_z80_crc
        .globl  _mu_crc16_core
        .globl  _mu_a_crc
        .globl  _mu_a_buf
        .globl  _mu_a_n

        .area   _DATA
ztpage: .ds     1               ; page of the CRC tables, 0 = not built
zpages: .ds     1
ztail:  .ds     1
ztabs:  .ds     767

        .area   _CODE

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
