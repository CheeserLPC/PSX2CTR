    .arm

    .macro P2C_STUB idx, sym
    .section .text.p2c_stubs.\sym, "ax", %progbits
    .align 2
    .global \sym
    .type \sym, %function
\sym:
    ldr pc, [pc, #-4]
    .word 0xDEAD0000 + \idx
    .size \sym, . - \sym
    .endm

#define PS1_ABI_IMPORT(idx, sym, field) P2C_STUB idx, sym
#include "ps1_abi_imports.h"
#undef PS1_ABI_IMPORT
