/* The monitor lives in the RTC fast memory of the ESP32. ESP-IDF and Arduino use at most the
 * first bytes of it. Core 0 reaches it on two buses: code from 0x400C0000, the same bytes as data
 * from 0x3FF80000. The bytes for Wi-Fi wait behind the middle of the RTC slow memory, of which apps use the
 * start. */
MEMORY {
    code (rx)  : ORIGIN = 0x400C0400, LENGTH = 0x1060
    data (rw)  : ORIGIN = 0x3FF81460, LENGTH = 0xBA0
    slow (rw)  : ORIGIN = 0x50001000, LENGTH = 0x800
}
ENTRY(mon_head)
SECTIONS {
    .text : { KEEP(*(.head)) *(.literal .literal.* .text .text.*) . = ALIGN(4); } > code
    .bss (NOLOAD) : { *(.bss .bss.* COMMON) . = ALIGN(16); . += 0x100; mon_stack_top = .; } > data
    /* Stack: the deepest chain of calls takes 112 bytes, and nothing else uses it. */
    .slow (NOLOAD) : { *(.slow) } > slow
    /DISCARD/ : { *(.comment) *(.xtensa.info) *(.xt.*) *(.eh_frame*) }
    /* Constants would need a third part. The code has none. */
    .rodata : { *(.rodata .rodata.*) } > code
    ASSERT(SIZEOF(.rodata) == 0, "The monitor must not have constants in memory")
    ASSERT(SIZEOF(.data) == 0, "The monitor must not have preset variables")
}
