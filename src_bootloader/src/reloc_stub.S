/*
 * StratosNX-CFW Bootloader - Position-independent IRAM payload relocator stub
 * Copies a staged payload from DRAM (0xC0000000) to IRAM (0x40010000)
 * and branches directly to its ARM entry point.
 */

.section .text
.arm
.align 2

.globl stratos_reloc_stub_start
.globl stratos_reloc_stub_end

/*
 * void (*)(u32 src_dram, u32 dst_iram, u32 aligned_size, u32 entry_iram)
 *   R0 = src_dram     (16-byte aligned)
 *   R1 = dst_iram     (0x40010000, 16-byte aligned)
 *   R2 = aligned_size (multiple of 16 bytes, > 0)
 *   R3 = entry_iram   (0x40010000, bit 0 == 0 for ARM mode)
 */
stratos_reloc_stub_start:
	MOV   SP, #0x40000000
	ORR   SP, SP, #0x7000
	MOV   R12, R3
1:
	LDMIA R0!, {R4-R7}
	STMIA R1!, {R4-R7}
	SUBS  R2, R2, #16
	BGT   1b
	BX    R12
stratos_reloc_stub_end:
