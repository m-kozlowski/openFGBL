.syntax unified
.cpu cortex-m7
.thumb

/* Before relocation every exception must be handled entirely in flash. */
.macro vectors reset, handler, fault, stack=__stack_top
    .word \stack
    .word \reset
    .word \handler  /* NMI */
    .word \fault  /* HardFault */
    .word \handler  /* MemManage */
    .word \handler  /* BusFault */
    .word \handler  /* UsageFault */
    .space 16
    .word \handler  /* SVC */
    .word \handler  /* DebugMon */
    .word 0
    .word \handler  /* PendSV */
    .word \handler  /* SysTick */
    .rept 150
    .word \handler
    .endr
.endm

.section .isr_vector, "a", %progbits
.p2align 10
.global openfgbl_vectors
openfgbl_vectors:
    vectors Reset_Handler, openfgbl_early_reset, openfgbl_early_reset

.section .ram_vectors, "a", %progbits
.p2align 10
.global openfgbl_ram_vectors
openfgbl_ram_vectors:
    vectors Default_Handler, Default_Handler, HardFault_Handler

.section .rescue_vectors, "a", %progbits
.p2align 10
    vectors openfgbl_rescue_entry, rescue_fault, rescue_fault, __rescue_stack_top

.section .rescue_code, "ax", %progbits
.thumb_func
rescue_fault:
    b rescue_fault

.section .text.Reset_Handler, "ax", %progbits
.p2align 2
.global Reset_Handler
.thumb_func
Reset_Handler:
    cpsid i

    ldr r0, =0x58004800  /* IWDG1_KR */
    ldr r1, =0x0000aaaa
    str r1, [r0]

    /* Latch the board's default supply before touching RAM (RM0433 Run*). */
    ldr r0, =0x58024800
    ldr r1, [r0, #12]  /* PWR_CR3 */
    bic r1, r1, #4     /* SCUEN */
    str r1, [r0, #12]
    ldr r2, =0x100000
.Lsupply:
    ldr r1, [r0, #4]   /* PWR_CSR1 */
    tst r1, #0x2000    /* ACTVOSRDY */
    bne .Lready
    subs r2, #1
    bne .Lsupply
    b openfgbl_early_reset
.Lready:
    ldr r0, =0xe000ed88  /* SCB_CPACR */
    ldr r1, [r0]
    ldr r2, =0x00f00000
    orrs r1, r2
    str r1, [r0]
    dsb
    isb

    ldr r0, =0xe000ed08  /* SCB_VTOR */
    ldr r1, =__vectors_start
    str r1, [r0]
    dsb
    isb

    ldr r0, =openfgbl_itcm_boot_info  /* Invalidate the previous handoff. */
    movs r1, #0
    str r1, [r0]

    /* Read-only RPC provider takes its identity from this boot's handoff. */
    ldr r0, =openfgbl_itcm_manifest
    ldr r1, =openfgbl_manifest
    ldm r1, {r2-r4}
    stm r0, {r2-r4}

    ldr r0, =__ramfunc_start
    ldr r1, =__ramfunc_end
    ldr r2, =__ramfunc_load
1:
    cmp r0, r1
    bhs 2f
    ldr r3, [r2], #4
    str r3, [r0], #4
    b 1b
2:
    ldr r0, =__data_start
    ldr r1, =__data_end
    ldr r2, =__data_load
5:
    cmp r0, r1
    bhs 6f
    ldr r3, [r2], #4
    str r3, [r0], #4
    b 5b
6:
    ldr r0, =__bss_start
    ldr r1, =__bss_end
    movs r2, #0
3:
    cmp r0, r1
    bhs 4f
    str r2, [r0], #4
    b 3b
4:
    /* From here on even the exception handlers survive a sector-zero erase. */
    dsb
    ldr r0, =0xe000ed08  /* SCB_VTOR */
    ldr r1, =openfgbl_ram_vectors
    str r1, [r0]
    dsb
    isb
    ldr lr, =Default_Handler
    ldr r0, =openfgbl_main
    bx r0

.thumb_func
openfgbl_early_reset:
    ldr r0, =0xe000ed0c
    ldr r1, =0x05fa0004
    str r1, [r0]
    dsb
    b .

/* Scrub DTCM before RSS starts either APPL or the AXI rescue image. */
.p2align 2
.global openfgbl_exit_secure_area
.thumb_func
openfgbl_exit_secure_area:
    ldr r2, =0xe000ed08
    ldr r3, =__vectors_start
    str r3, [r2]
    dsb
    isb
    ldr r2, =__ramfunc_start
    ldr r3, =__stack_top
    msr msp, r3
    movs r4, #0
4:
    str r4, [r2], #4
    cmp r2, r3
    blo 4b
    dsb
    ldr r1, =0x97a0fa17  /* Request debug access after RSS closes the area. */
    ldr r2, =0x1ff09514  /* RSS_exitSecureArea pointer slot, RM0433 5.4.2 */
    ldr r2, [r2]
    blx r2
    b openfgbl_early_reset

.section .text.Default_Handler, "ax", %progbits
.p2align 2
.global Default_Handler
.thumb_func
Default_Handler:
    b Default_Handler

.section .text.openfgbl_jump_to_appl, "ax", %progbits
.p2align 2
.global openfgbl_jump_to_appl
.thumb_func
openfgbl_jump_to_appl:
    msr msp, r0
    bx r1
