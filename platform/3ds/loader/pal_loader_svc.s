    .arm
    .align 2

@ void pal_svc_icache_invalidate_all(void)
@ Luma3DS custom SVC 0x94 (InvalidateEntireInstructionCache).
@ Note: Do NOT use SVC 0x93 (InvalidateInstructionCacheRange / mcr c7,c5,1) on
@ RX-only pages — ARM11 MPCore raises an I-cache maintenance fault (DFSR=0x804)
@ when c7,c5,1 targets a page without WRITE permission.
    .section .text.pal_svc_icache_invalidate_all, "ax", %progbits
    .global pal_svc_icache_invalidate_all
    .type pal_svc_icache_invalidate_all, %function
pal_svc_icache_invalidate_all:
    svc 0x94
    bx lr
    .size pal_svc_icache_invalidate_all, . - pal_svc_icache_invalidate_all

@ s32 pal_icache_backdoor_cb(void)
@ Executed in ARM11 supervisor mode via svcBackdoor (0x7B).
    .section .text.pal_icache_backdoor_cb, "ax", %progbits
    .global pal_icache_backdoor_cb
    .type pal_icache_backdoor_cb, %function
pal_icache_backdoor_cb:
    mov r0, #0
    mcr p15, 0, r0, c7, c10, 4   @ DSB (Data Synchronization Barrier)
    mcr p15, 0, r0, c7, c5, 0    @ Invalidate entire instruction cache & BTC
    mcr p15, 0, r0, c7, c5, 6    @ Flush entire branch target cache
    mcr p15, 0, r0, c7, c5, 4    @ Prefetch flush (ISB)
    mov r0, #0
    bx lr
    .size pal_icache_backdoor_cb, . - pal_icache_backdoor_cb
