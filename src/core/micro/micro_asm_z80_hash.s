; micro_asm_z80_hash.s -- Insert consecutive BoltLite hashes on the Z80.
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .module micro_asm_z80_hash
        .globl  _mu_lite_hash_z80
        .globl  _mu_head

        .area   _DATA
count:  .ds     1

        .area   _CODE

; SDCC call(1): p in HL, first position in DE, count (1..65) on the stack.
; Remove the stack argument, insert count triples, and return the first old
; position in DE. IX, IY and the shadow registers are preserved.
_mu_lite_hash_z80:
        ex      (sp),hl
        pop     bc                      ; p
        ex      (sp),hl                 ; count, return address back on the stack
        ld      a,l
        ld      (count),a
        call    hash
        ld      a,(hl)
        ld      (hl),e
        inc     hl
        push    af
        ld      a,(hl)
        ld      (hl),d
        push    af
        jr      more
next:   inc     de
        call    hash
        ld      (hl),e
        inc     hl
        ld      (hl),d
more:   ld      a,(count)
        dec     a
        ld      (count),a
        jr      nz,next
        pop     af
        ld      d,a
        pop     af
        ld      e,a
        ret

; Hash = (p[0] xor ((p[1] xor (p[2] << 2)) << 2)) & 511.
; BC moves from p to p+1. Return the address of the 16-bit entry in HL.
hash:   ld      a,(bc)
        push    af
        inc     bc
        ld      a,(bc)
        ld      l,a
        inc     bc
        ld      a,(bc)
        dec     bc
        add     a,a
        add     a,a
        xor     l
        add     a,a
        add     a,a
        ld      h,#0
        rl      h                       ; hash bit 8
        ld      l,a
        pop     af
        xor     l
        ld      l,a
        add     hl,hl
        push    de
        ld      de,#_mu_head
        add     hl,de
        pop     de
        ret
