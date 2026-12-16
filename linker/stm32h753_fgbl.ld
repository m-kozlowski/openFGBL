ENTRY(Reset_Handler)

MEMORY
{
    FLASH_VECTORS (rx) : ORIGIN = 0x08000000, LENGTH = 0x4000
    FLASH_ID      (rx) : ORIGIN = 0x08004000, LENGTH = 0x30
    FLASH_CODE    (rx) : ORIGIN = 0x08004030, LENGTH = 0x1bfce
    DTCM         (rwx) : ORIGIN = 0x20000000, LENGTH = 0x20000
    SRAM1        (rw)  : ORIGIN = 0x30000000, LENGTH = 0x20000
    SRAM2        (rw)  : ORIGIN = 0x30020000, LENGTH = 0x20000
    AXI          (rwx) : ORIGIN = 0x24000000, LENGTH = 0x80000
}

openfgbl_itcm_manifest = 0x0000fef0;
openfgbl_itcm_boot_info = 0x0000ff00;
__stack_top = ORIGIN(DTCM) + LENGTH(DTCM);
/* Include the RSA-4096 verification workspace and exception frames. */
__stack_limit = __stack_top - 0x3000;

SECTIONS
{
    .isr_vector :
    {
        __vectors_start = .;
        KEEP(*(.isr_vector))
        __vectors_end = .;
    } > FLASH_VECTORS

    .boot_id :
    {
        KEEP(*(.boot_id))
    } > FLASH_ID

    .manifest :
    {
        KEEP(*(.manifest))
    } > FLASH_ID

    .text :
    {
        KEEP(*(.text.Reset_Handler))
        *(.text.secure_read)
        *(.text.secure_options)
        . = ALIGN(4);
    } > FLASH_CODE

    /* Only the last-resort RSS handoff installs this independent image. */
    .rescue : AT(LOADADDR(.text) + SIZEOF(.text))
    {
        __rescue_start = .;
        KEEP(*(.rescue_vectors))
        *(.rescue_code)
        . = ALIGN(4);
        __rescue_end = .;
    } > AXI
    __rescue_load = LOADADDR(.rescue);
    __rescue_stack_top = ORIGIN(AXI) + LENGTH(AXI);

    .ramfunc : AT(LOADADDR(.rescue) + SIZEOF(.rescue))
    {
        __ramfunc_start = .;
        KEEP(*(.ram_vectors))
        *(.text*)
        *(.rodata*)
        *(.ramfunc*)
        *(.ARM.exidx*)
        . = ALIGN(4);
        __ramfunc_end = .;
    } > DTCM
    __ramfunc_load = LOADADDR(.ramfunc);

    .data : AT(LOADADDR(.ramfunc) + SIZEOF(.ramfunc))
    {
        __data_start = .;
        *(.data*)
        . = ALIGN(4);
        __data_end = .;
    } > DTCM
    __data_load = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(4)
    {
        __bss_start = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > DTCM

    /* The CAN service enables the D2 SRAM1 clock before first use. */
    .sector_copy (NOLOAD) :
    {
        *(.sector_copy)
    } > SRAM1

    .ble_rx (NOLOAD) :
    {
        *(.ble_rx)
    } > SRAM2

    /DISCARD/ : { *(.comment) *(.note*) }
}

ASSERT(__vectors_start == 0x08000000, "reset vectors moved")
ASSERT(SIZEOF(.isr_vector) == 166 * 4, "unexpected STM32H753 vector count")
ASSERT(__rescue_start == 0x24000000 && SIZEOF(.rescue) <= 0xffff, "invalid AXI rescue image")
ASSERT(openfgbl_ram_vectors == ORIGIN(DTCM), "RAM vector table moved")
ASSERT(SIZEOF(.boot_id) == 0x24, "legacy boot ID must be 36 bytes")
ASSERT(ADDR(.manifest) == 0x08004024 && SIZEOF(.manifest) == 12, "manifest layout")
ASSERT(__data_load + SIZEOF(.data) <= ORIGIN(FLASH_CODE) + LENGTH(FLASH_CODE), "flash data exceeds FGBL")
ASSERT(__bss_end <= __stack_limit, "DTCM data overlaps the stack")
ASSERT(SIZEOF(.ble_rx) == 8192, "BLE receive ring must fit 8 KiB")
ASSERT(SIZEOF(.sector_copy) == LENGTH(SRAM1), "CAN sector copy must fit SRAM1")
