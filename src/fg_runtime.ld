PHDRS {
    text PT_LOAD FLAGS(5);
}
SECTIONS {
    . = 0x0;
    .text : {
        *(.text.entry)
        *(.text*)
        *(.rodata*)
    } :text
    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
        *(.got*)
        *(.plt*)
        *(.bss*)
        *(.data*)
    }
}
