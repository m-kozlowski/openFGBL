.syntax unified
.cpu cortex-m7
.thumb

.macro copy_words load
.global \load
\load:
    ldr r3, [r0]
    adds r0, #4
    str r3, [r1], #4
    subs r2, #4
    cmp r2, #4
    bhs \load
.endm

/* Read a protected sector's CRC input from within that same sector. */
.section .text.secure_read, "ax", %progbits
.global openfgbl_secure_copy
.thumb_func
openfgbl_secure_copy:
    copy_words openfgbl_secure_load
    movs r0, #1
    bx lr

.section .text.openfgbl_flash_copy, "ax", %progbits
.global openfgbl_flash_copy
.global openfgbl_flash_failed
.thumb_func
openfgbl_flash_copy:
    cbz r2, 1f
    orr r3, r0, r1
    tst r3, #3
    bne openfgbl_flash_byte
    cmp r2, #4
    blo openfgbl_flash_byte
    copy_words openfgbl_flash_load
    cbz r2, 1f
.global openfgbl_flash_byte
openfgbl_flash_byte:
    ldrb r3, [r0]
    adds r0, #1
    strb r3, [r1], #1
    subs r2, #1
    bne openfgbl_flash_byte
1:
    movs r0, #1
    bx lr
openfgbl_flash_failed:
    movs r0, #0
    bx lr

/* Boot and service run in thread mode on MSP, with IRQs masked. */
.global HardFault_Handler
.thumb_func
HardFault_Handler:
    mrs r0, msp
    b openfgbl_flash_fault
