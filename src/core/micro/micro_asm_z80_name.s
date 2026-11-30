; micro_asm_z80_name.s -- Z80 name check for BoltPack Micro (EXPERIMENTAL). sdasz80 syntax
; (SDCC), plain Z80. Build micro_crc.c with -DMU_ASM_NAME and link micro_asm_z80_name_glue.c.
; Replaces mu_name_ok (section 5.2 of the Micro specification): 1 to 63 bytes of well-formed
; UTF-8 (no overlong forms, no surrogates, nothing above U+10FFFF), no control characters
; (U+0000 to U+001F, U+007F), no "/" or "\", and not "." or "..".
;
; _mu_name_core: the name is _mu_a_namelen bytes at _mu_a_name. _mu_a_ok = 1 if the name is
; acceptable, 0 if not. AF, BC, DE and HL are clobbered; IX and IY are not touched.
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .module micro_asm_z80_name
        .globl  _mu_name_core
        .globl  _mu_a_name
        .globl  _mu_a_namelen
        .globl  _mu_a_ok

        .area   _CODE

_mu_name_core:
        ld      hl,(_mu_a_namelen)
        ld      a,h
        or      a
        jp      nz,fail
        ld      a,l
        or      a
        jp      z,fail
        cp      #64
        jp      nc,fail
        ld      b,a                     ; B = bytes left
        ld      hl,(_mu_a_name)         ; HL = next byte
        cp      #2
        jr      nc,ge2
        ld      a,(hl)                  ; one byte: not "."
        cp      #'.'
        jp      z,fail
        jr      loop
ge2:    jr      nz,loop                 ; longer than two
        ld      a,(hl)                  ; two bytes: not ".."
        cp      #'.'
        jr      nz,loop
        inc     hl
        ld      a,(hl)
        dec     hl
        cp      #'.'
        jp      z,fail
loop:   ld      a,(hl)
        inc     hl
        dec     b
        bit     7,a
        jr      nz,mb
        cp      #0x20
        jp      c,fail
        cp      #0x7F
        jp      z,fail
        cp      #'/'
        jp      z,fail
        cp      #0x5C                   ; backslash
        jp      z,fail
next:   ld      a,b
        or      a
        jr      nz,loop
        ld      a,#1
        ld      (_mu_a_ok),a
        ret
fail:   xor     a
        ld      (_mu_a_ok),a
        ret

; the next byte must exist and be a continuation byte (10xxxxxx); returns it in A, carry set if not
cont:   ld      a,b
        or      a
        jr      z,cfail
        ld      a,(hl)
        inc     hl
        dec     b
        ld      e,a
        and     #0xC0
        cp      #0x80
        jr      nz,cfail
        ld      a,e
        or      a                       ; carry clear
        ret
cfail:  scf
        ret

mb:     ld      c,a                     ; the lead byte
        cp      #0xC2
        jp      c,fail                  ; a continuation byte, or C0 and C1 (overlong)
        cp      #0xE0
        jr      c,m1                    ; C2..DF: one more byte
        cp      #0xF0
        jr      c,m2                    ; E0..EF: two more
        cp      #0xF5
        jp      nc,fail
        call    cont                    ; F0..F4: three more
        jp      c,fail
        ld      d,a
        ld      a,c
        cp      #0xF0
        jr      nz,m3a
        ld      a,d
        cp      #0x90                   ; F0 90..BF
        jp      c,fail
        jr      m3c
m3a:    cp      #0xF4
        jr      nz,m3c
        ld      a,d
        cp      #0x90                   ; F4 80..8F
        jp      nc,fail
m3c:    call    cont
        jp      c,fail
        call    cont
        jp      c,fail
        jp      next
m1:     call    cont
        jp      c,fail
        jp      next
m2:     call    cont
        jp      c,fail
        ld      d,a
        ld      a,c
        cp      #0xE0
        jr      nz,m2a
        ld      a,d
        cp      #0xA0                   ; E0 A0..BF
        jp      c,fail
        jr      m2c
m2a:    cp      #0xED
        jr      nz,m2c
        ld      a,d
        cp      #0xA0                   ; ED 80..9F
        jp      nc,fail
m2c:    call    cont
        jp      c,fail
        jp      next
