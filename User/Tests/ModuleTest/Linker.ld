OUTPUT_FORMAT(elf64-x86-64)
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start)

PHDRS
{
    text PT_LOAD FLAGS(5);    /* R | X */
    rodata PT_LOAD FLAGS(4);  /* R */
    data PT_LOAD FLAGS(6);    /* R | W */
    dynamic PT_DYNAMIC FLAGS(6);
}

SECTIONS
{
    . = 0x0000000040000000;

    .text : ALIGN(0x1000)
    {
        *(.text .text.*)
        *(.plt .plt.*)
    } :text

    . = ALIGN(0x1000);

    .rodata : ALIGN(0x1000)
    {
        *(.rodata .rodata.*)
    } :rodata

    .dynsym : { *(.dynsym) } :rodata
    .dynstr : { *(.dynstr) } :rodata
    .hash : { *(.hash) } :rodata
    .gnu.hash : { *(.gnu.hash) } :rodata
    .rela.dyn : { *(.rela.dyn) } :rodata
    .rela.plt : { *(.rela.plt) } :rodata

    . = ALIGN(0x1000);

    .data : ALIGN(0x1000)
    {
        *(.data .data.*)
    } :data

    .got : ALIGN(8) { *(.got .got.*) } :data

    .init_array : ALIGN(8)
    {
        __init_array_start = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
    } :data

    .fini_array : ALIGN(8)
    {
        __fini_array_start = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*)))
        KEEP(*(.fini_array))
        __fini_array_end = .;
    } :data

    .dynamic : ALIGN(8)
    {
        *(.dynamic)
    } :data :dynamic

    .bss (NOLOAD) :
    {
        *(.bss .bss.* COMMON)
    } :data

    /DISCARD/ :
    {
        *(.interp)
        *(.comment)
        *(.eh_frame .eh_frame.*)
        *(.note .note.*)
    }
}
