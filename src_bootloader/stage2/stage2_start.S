/*
 * StratosNX-CFW Bootloader - Stage 2 DRAM Entry Point & Header
 * Loaded by Stage 1 at 0x81000000; entry executed at 0x81000040 (ARM mode).
 * License: GNU GPLv2
 */

.section ._stage2_hdr, "a"
.align 2
.globl _stage2_hdr
_stage2_hdr:
	.word 0x32584E53          /* magic: "SNX2" */
	.word 1                   /* version: 1 */
	.word 0x81000000          /* load_addr */
	.word 0x81000040          /* entry_addr */
	.word 0                   /* image_size (patched by pack_stage2.py) */
	.word 0                   /* payload_crc32 (patched by pack_stage2.py) */
	.word __bss_end           /* bss_end */
	.word 1                   /* flags: STAGE2_FLAG_BT_ENABLED */
	.space 32, 0              /* reserved */

.section .text._stage2_start
.arm

.extern memset
.type memset, %function

.extern _irq_setup
.type _irq_setup, %function

.globl _stage2_start
.type _stage2_start, %function
_stage2_start:
	/* Place initial stack safely inside Stage 2 DRAM window before zeroing BSS */
	LDR SP, =0x81FFF000

	/* Zero Stage 2 .bss */
	LDR R0, =__bss_start
	EOR R1, R1, R1
	LDR R2, =__bss_end
	SUB R2, R2, R0
	BL memset

	/* Install Stage 2 BPMP IRQ/FIQ/Abort vectors and branch to ipl_main */
	B _irq_setup
	B .

.globl pivot_stack
.type pivot_stack, %function
pivot_stack:
	MOV SP, R0
	BX LR
