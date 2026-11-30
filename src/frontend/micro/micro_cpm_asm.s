; micro_cpm_asm.s -- startup and BDOS call for the CP/M-80 BoltPack Micro programs
; (EXPERIMENTAL). sdasz80 syntax (SDCC). The program is linked at 0100h, with the stack
; at the top of the TPA (the BDOS entry address at 0006h), and clears its data area (the
; program file holds no zeros for it, and CP/M leaves free memory as it was).
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .module micro_cpm_asm
        .globl  _cpm_start
        .globl  _cpm_bdos_call
        .globl  _cpm_fn
        .globl  _cpm_de
        .globl  _cpm_a

        .globl  s__DATA
        .globl  l__DATA

        .area   _HEADER (ABS)
        .org    0x0100
        jp      cpm_boot

        .area   _CODE
; CP/M does not clear free memory, and the file holds no data area: clear it here.
cpm_boot:
        ld      hl,(0x0006)
        ld      sp,hl
        ld      hl,#s__DATA
        ld      (hl),#0
        ld      de,#s__DATA+1
        ld      bc,#l__DATA-1
        ldir
        call    _cpm_start
        jp      0x0000                  ; warm boot

        .area   _CODE
        .area   _GSINIT
        .area   _GSFINAL
        .area   _DATA
        .area   _INITIALIZED
        .area   _BSEG
        .area   _BSS
        .area   _HEAP

        .area   _CODE
; bd_fn = BDOS function, bd_de = DE; the result in A is left in bd_a.
_cpm_bdos_call:
        push    ix
        push    iy
        ld      a,(_cpm_fn)
        ld      c,a
        ld      de,(_cpm_de)
        call    0x0005
        ld      (_cpm_a),a
        pop     iy
        pop     ix
        ret
