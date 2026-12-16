ENTRY(_start)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 240K
    RAM   (xrw) : ORIGIN = 0x20000000, LENGTH = 12K
}

SECTIONS
{
    .init : { KEEP(*(.init)) } > FLASH

    .highcode ORIGIN(RAM) : AT(LOADADDR(.init) + SIZEOF(.init))
    {
        _highcode_vma_start = .;
        KEEP(*(.vector))
        *(.highcode .highcode.*)
        . = ALIGN(4);
        _highcode_vma_end = .;
    } > RAM
    _highcode_lma = LOADADDR(.highcode);

    .text (LOADADDR(.highcode) + SIZEOF(.highcode)) : ALIGN(4)
    {
        *(.handle_reset .vector_handler)
        *(.cold_flash)
        *(.text .text.*)
        *(.rodata .rodata.* .srodata .srodata.*)
        . = ALIGN(4);
    } > FLASH

    .data : ALIGN(4)
    {
        _data_vma = .;
        __global_pointer$ = . + 0x800;
        *(.data .data.* .sdata .sdata.* .srodata .srodata.*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT> FLASH
    _data_lma = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(4)
    {
        _sbss = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        *(.COMMON)
        . = ALIGN(4);
        _ebss = .;
        _end = .;
    } > RAM

    __ram_end = ALIGN(ADDR(.bss) + SIZEOF(.bss), 4);
    __stack_bottom = ORIGIN(RAM) + LENGTH(RAM) - __stack_size;
    .stack __stack_bottom (NOLOAD) :
    {
        . += __stack_size;
        _eusrstack = .;
    } > RAM
    __flash_end = ALIGN(LOADADDR(.data) + SIZEOF(.data), 4);

    /DISCARD/ : { *(.comment .note .eh_frame .eh_frame.*) }

    ASSERT(_start == 0, "application must own reset entry")
    ASSERT(SIZEOF(.init) == 4, "WCH option word requires a 4-byte startup jump")
    ASSERT(ADDR(.bss) + SIZEOF(.bss) <= __stack_bottom, "RAM data overlaps reserved stack")
    ASSERT((__stack_bottom & 255) == 0 && (_eusrstack & 15) == 0, "stack bounds misaligned")
    ASSERT((_vector_base & 1023) == 0, "RAM vector must be 1024-byte aligned")
    ASSERT(__flash_end <= ORIGIN(FLASH) + LENGTH(FLASH), "image exceeds Flash")
}
