/* 架构档案 aarch64 的游戏链接脚本：链接到 0 地址，由加载器读入内存后按重定位表加上加载基址
 * （基址按 4KB 对齐：代码用 ADRP 按页寻址）。
 * 布局：代码和只读数据、.init_array、可写数据，然后是 BSS（加载器清零）。规则见 docs/sdk-and-abi.md。 */
ENTRY(gw_main)

SECTIONS
{
    . = 0;
    .text : {
        *(.text .text.*)
        __text_end = .; /* 指令到这里为止，写进代码段（docs/game-package.md 的 text_size） */
        . = ALIGN(4096); /* 沙箱里指令所在的页只读、可执行，别的页不可执行（docs/sandbox.md）：不能混在一页 */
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
