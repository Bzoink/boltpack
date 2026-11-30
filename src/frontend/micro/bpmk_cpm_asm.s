; bpmk_cpm_asm.s -- startup and BDOS call for the CP/M-80 BoltPack Micro creator
; (EXPERIMENTAL). sdasz80 syntax (SDCC). The program is linked at 0100h, with the stack
; at the top of the TPA (the BDOS entry address at 0006h).
;
; Copyright (C) 2026 Tony Mattsson
; Licensed under the BSD 2-Clause License

        .module bpmk_cpm_asm
        .globl  _bpmk_cpm_start
        .globl  _bpmk_bdos
        .globl  _bd_fn
        .globl  _bd_de
        .globl  _bd_a

        .area   _HEADER (ABS)
        .org    0x0100
        ld      hl,(0x0006)
        ld      sp,hl
        call    _bpmk_cpm_start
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
_bpmk_bdos:
        push    ix
        push    iy
        ld      a,(_bd_fn)
        ld      c,a
        ld      de,(_bd_de)
        call    0x0005
        ld      (_bd_a),a
        pop     iy
        pop     ix
        ret
