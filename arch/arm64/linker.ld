OUTPUT_FORMAT("elf64-littleaarch64")
OUTPUT_ARCH(aarch64)
ENTRY(_start)

KBASE = 0xffff800000000000;

PHDRS
{
    boot_text PT_LOAD FLAGS(5); /* low identity bootstrap text: R X */
    boot_data PT_LOAD FLAGS(6); /* low identity bootstrap data/stack: R W */
    text PT_LOAD FLAGS(5); /* high-half kernel text: R X */
    data PT_LOAD FLAGS(6); /* high-half kernel data: R W */
}

SECTIONS
{
    . = 0x80000;
    __boot_start = .;

    .boot.text : {
        KEEP(*(.boot.text))
    } :boot_text

    . = ALIGN(4096);
    .boot.data : {
        *(.boot.data .boot.data.*)
    } :boot_data

    . = ALIGN(4096);
    .boot.bss (NOLOAD) : {
        __boot_bss_start = .;
        *(.boot.bss .boot.bss.*)
        . = ALIGN(16);
        __boot_bss_end = .;
    } :boot_data

    __boot_end = .;

    /*
     * The C kernel is linked in the high half through TTBR1. Its load image
     * stays physically contiguous after the bootstrap code.
     */
    . = __boot_end + KBASE;
    __image_start = .;

    .text : AT(ADDR(.text) - KBASE) {
        *(.text .text.*)
    } :text

    .rodata : AT(ADDR(.rodata) - KBASE) {
        *(.rodata .rodata.*)
    } :text

    .data : AT(ADDR(.data) - KBASE) {
        __data_start = .;
        *(.data .data.*)
        *(.got .got.*)
        __data_end = .;
    } :data

    .bss (NOLOAD) : AT(ADDR(.bss) - KBASE) {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(16);
        __bss_end = .;
    } :data

    .stacks (NOLOAD) : AT(ADDR(.stacks) - KBASE) {
        __stacks_start = .;
        KEEP(*(.stacks))
        __stacks_end = .;
    } :data

    . = ALIGN(4096);
    __image_end = .;

    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
