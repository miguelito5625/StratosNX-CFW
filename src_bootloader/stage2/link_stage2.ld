/*
 * StratosNX-CFW Bootloader - Stage 2 Linker Script (DRAM 0x81000000)
 *
 * Fits cleanly inside the 16 MiB NYX_LOAD_ADDR slot (0x81000000..0x81FFFFFF),
 * above HOS_RSVD (0x80000000..0x80FFFFFF) and below IPL_HEAP_START (0x82000000).
 */
ENTRY(_stage2_start)

SECTIONS {
	PROVIDE(__s2_start = 0x81000000);
	. = __s2_start;

	.stage2_hdr : {
		KEEP(*(._stage2_hdr));
		. = 0x40;
	}

	.text : {
		*(.text._stage2_start);
		*(.text._irq_setup);
		*(.text*);
	}

	.data : {
		*(.data*);
		*(.rodata*);
		. = ALIGN(0x10);
	}

	__s2_end = .;

	.bss : {
		__bss_start = .;
		*(COMMON)
		*(.bss*)
		. = ALIGN(0x10);
		__bss_end = .;
	}
}
