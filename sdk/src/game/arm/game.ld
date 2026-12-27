/* Linker script for games on the device: linked at address 0; the loader reads the game into the game area and
 * adds the load base by the relocation table.
 * Layout: code and read-only data, .init_array, writable data, then BSS (zeroed by the loader). The rules are
 * in docs/sdk-and-abi.md. */
ENTRY(gw_main)

SECTIONS
{
    . = 0;
    .text : {
        *(.text .text.*)
        __text_end = .; /* the instructions end here; written to the code section (text_size in docs/game-package.md) */
        *(.rodata .rodata.*)
        . = ALIGN(4);
    }
    .ARM.exidx : {
        *(.ARM.exidx .ARM.exidx.*)
    }
    .init_array : {
        . = ALIGN(4);
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
    }
    .data : {
        . = ALIGN(4);
        *(.data .data.*)
        . = ALIGN(4);
    }
    .bss (NOLOAD) : {
        . = ALIGN(4);
        *(.bss .bss.* COMMON)
        . = ALIGN(8);
    }
    /DISCARD/ : {
        *(.fini_array .fini_array.*)
        *(.preinit_array)
    }
}
