; micro_asm_z80_match.s -- Z80 BoltLite byte-match loop for SDCC.
; This replaces the inner C byte-comparison loops in micro_enc.c. Search setup,
; hash handling and bitstream generation remain in C.
;
; Input pointers and limit are passed through globals by the C bridge. The
; encoder only requests limits of 10 or 66 bytes. Returns the match length in
; _mu_z_match_result. AF, BC, DE and HL are clobbered; IX and IY are preserved.
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .module micro_asm_z80_match
        .globl  _mu_lite_match_z80_core
        .globl  _mu_z_match_a
        .globl  _mu_z_match_b
        .globl  _mu_z_match_n
        .globl  _mu_z_match_result

        .area   _CODE

_mu_lite_match_z80_core:
        ld      hl,(_mu_z_match_a)
        ld      de,(_mu_z_match_b)
        ld      bc,(_mu_z_match_n)
        ld      a,c
        ld      b,a                     ; limit (at most 66)
        ld      c,#0                    ; bytes matched
        ld      a,b
        or      a
        jr      z,done
loop:   ld      a,(de)
        cp      (hl)
        jr      nz,done
        inc     de
        inc     hl
        inc     c
        djnz    loop
done:   ld      l,c
        ld      h,#0
        ld      (_mu_z_match_result),hl
        ret
