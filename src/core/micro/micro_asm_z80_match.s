; micro_asm_z80_match.s -- Z80 BoltLite byte comparison for SDCC.
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .module micro_asm_z80_match
        .globl  _mu_lite_match_z80

        .area   _CODE

; SDCC call(1): a in HL, b in DE, limit (0..66) on the stack.
; Remove the stack argument and return the number of matching bytes in DE.
_mu_lite_match_z80:
        ex      (sp),hl
        pop     bc                      ; a
        ex      (sp),hl                 ; limit, return address back on the stack
        ld      a,l
        ld      h,b
        ld      l,c
        ld      b,a
        ld      c,a
        or      a
        jr      z,done
loop:   ld      a,(de)
        cp      (hl)
        jr      nz,done
        inc     de
        inc     hl
        djnz    loop
done:   ld      a,c
        sub     b
        ld      e,a
        ld      d,#0
        ret
