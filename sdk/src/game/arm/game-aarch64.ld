/* Linker script for games on the aarch64 architecture profile: linked at address 0; the loader reads the game
 * into memory and adds the load base by the relocation table (the base is aligned to 4 KB, because code
 * addresses pages with ADRP).
 * Layout: code and read-only data, .init_array, writable data, then BSS (zeroed by the loader). The rules are
 * in docs/sdk-and-abi.md. */
ENTRY(gw_main)

SECTIONS
{
    . = 0;
    .text : {
        *(.text .text.*)
        __text_end = .; /* the instructions end here; written to the code section (text_size in docs/game-package.md) */
        . = ALIGN(4096); /* in the sandbox, pages with instructions are read-only and executable and other pages are
                          * not executable (docs/sandbox.md), so the two must not share a page */
        *(.rodata .rodata.*)
        . = ALIGN(8);
    }
    .init_array : {
        . = ALIGN(8);
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
    }
    .data : {
        . = ALIGN(8);
        *(.data .data.*)
        . = ALIGN(8);
    }
    .bss (NOLOAD) : {
        . = ALIGN(8);
        *(.bss .bss.* COMMON)
        . = ALIGN(8);
    }
    /DISCARD/ : {
        *(.fini_array .fini_array.*)
        *(.preinit_array)
        *(.eh_frame .eh_frame.*)
    }
}
