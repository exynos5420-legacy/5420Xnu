/* cpu1mon: runs identity-mapped at MON_BASE (0x5A000000), see mon.h for the layout */
ENTRY(_start)
SECTIONS {
	. = 0x5A000000;
	.text : { KEEP(*(.text.start)) *(.text*) }
	.rodata : { *(.rodata*) }
	.data : { *(.data*) }
	. = ALIGN(64);
	__bss_start = .;
	.bss : { *(.bss*) *(COMMON) }
	. = ALIGN(64);
	__bss_end = .;
	/DISCARD/ : { *(.ARM.exidx*) *(.ARM.attributes) *(.comment) *(.note*) }
}
