; Minimal startup for the ucsim_z80 tests: set the stack, call main, halt.
        .module crt0
        .globl  _main
        .area   _HEADER (ABS)
        .org    0
        di
        ld      sp,#0xFFF0
        call    _main
        halt
        .area   _CODE
        .area   _GSINIT
        .area   _GSFINAL
        .area   _DATA
        .area   _INITIALIZED
        .area   _BSEG
        .area   _BSS
        .area   _HEAP
