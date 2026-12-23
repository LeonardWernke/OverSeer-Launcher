/* Everything runs in RAM. The two mapped segments only satisfy the bootloader; the low 16 bits
 * of their addresses must match their place in the image (checked in scripts/build_loader.py). */
ENTRY(loader_main)
MEMORY
{
    desc (r)   : ORIGIN = 0x3F400020, LENGTH = 0x200
    irom (r)   : ORIGIN = 0x400D0128, LENGTH = 0x100
    iram (rx)  : ORIGIN = 0x40080000, LENGTH = 0x8000
    dram (rw)  : ORIGIN = 0x3FFB0000, LENGTH = 0x8000
}
SECTIONS
{
    .desc : { KEEP(*(.desc)) } > desc
    .irom : { KEEP(*(.irom)) } > irom
    .iram : ALIGN(4) { *(.literal .literal.* .text .text.*) . = ALIGN(4); } > iram
    .dram : ALIGN(4) { *(.rodata .rodata.* .data .data.*) . = ALIGN(4); } > dram
    .bss (NOLOAD) : ALIGN(4) { _bss_start = .; *(.bss .bss.* COMMON) . = ALIGN(4); _bss_end = .; } > dram
    /DISCARD/ : { *(.comment .note.* .xt.* .eh_frame .xtensa.info .debug*) }
}
