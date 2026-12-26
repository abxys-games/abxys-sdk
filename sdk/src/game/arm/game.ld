/* 游戏在设备上的链接脚本：链接到 0 地址，由加载器读入游戏区后按重定位表加上加载基址。
 * 布局：代码和只读数据、.init_array、可写数据，然后是 BSS（加载器清零）。规则见 docs/sdk-and-abi.md。 */
ENTRY(gw_main)

SECTIONS
{
    . = 0;
    .text : {
        *(.text .text.*)
        __text_end = .; /* 指令到这里为止，写进代码段（docs/game-package.md 的 text_size） */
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
