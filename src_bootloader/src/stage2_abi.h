/*
 * StratosNX-CFW Bootloader - Stage 1 (IRAM) <-> Stage 2 (DRAM) ABI
 *
 * Memory Map Verification (Tegra X1/X1+ BPMP):
 *   0x40008000 - 0x40028000 : Stage 1 IPL in IRAM (128 KiB max)
 *   0x80000000 - 0x80FFFFFF : HOS_RSVD (16 MiB - untouched)
 *   0x81000000 - 0x81EFFFFF : Stage 2 Boot Menu code/data/bss (15 MiB, mapped RWX+CACHED by BPMP MMU)
 *   0x81F00000 - 0x81FFF000 : Stage 2 SYS stack (grows down from 0x81FFF000)
 *   0x81FFF800 - 0x81FFFFFF : Stage 1 -> Stage 2 handoff metadata (2 KiB)
 *   0x82000000 - 0x91FFFFFF : DRAM Heap (256 MiB, IPL_HEAP_START)
 *   0xC0000000 - 0xC0FFFFFF : EXT_PAYLOAD_DRAM_ADDR (chainload staging)
 *
 * License: GNU GPLv2
 */
#ifndef _STRATOS_STAGE2_ABI_H_
#define _STRATOS_STAGE2_ABI_H_

#include <utils/types.h>

#define STAGE2_FILE_PATH       "StratosNX/bootmenu.bin"

#define STAGE2_MAGIC           0x32584E53u /* "SNX2" */
#define STAGE2_ABI_VERSION     1u

#define STAGE2_LOAD_ADDR       0x81000000u /* NYX_LOAD_ADDR */
#define STAGE2_ENTRY_OFFSET    0x00000040u
#define STAGE2_ENTRY_ADDR      (STAGE2_LOAD_ADDR + STAGE2_ENTRY_OFFSET)
#define STAGE2_MAX_END_ADDR    0x81F00000u
#define STAGE2_MAX_IMAGE_SIZE  0x00400000u /* 4 MiB max Stage 2 binary on SD */
#define STAGE2_STACK_TOP       0x81FFF000u
#define STAGE2_HANDOFF_ADDR    0x81FFF800u

#define STAGE2_FLAG_BT_ENABLED (1u << 0)

#define STAGE1_HANDOFF_MAGIC   0x31484E53u /* "SNH1" */
#define STAGE1_HANDOFF_VERSION 1u

/* Exact 64-byte Stage 2 image header placed at 0x81000000 */
typedef struct __attribute__((packed)) _stratos_stage2_hdr_t
{
	u32 magic;         /* STAGE2_MAGIC ("SNX2") */
	u32 version;       /* STAGE2_ABI_VERSION (1) */
	u32 load_addr;     /* STAGE2_LOAD_ADDR (0x81000000) */
	u32 entry_addr;    /* STAGE2_ENTRY_ADDR (0x81000040) */
	u32 image_size;    /* Total binary file size in bytes */
	u32 payload_crc32; /* IEEE 802.3 CRC32 over bytes [0x40 .. image_size) */
	u32 bss_end;       /* Link-time __bss_end (validated < STAGE2_MAX_END_ADDR) */
	u32 flags;         /* STAGE2_FLAG_* */
	u8  reserved[32];
} stratos_stage2_hdr_t;

/* Handoff block written by Stage 1 at STAGE2_HANDOFF_ADDR before jumping */
typedef struct __attribute__((packed)) _stratos_stage1_handoff_t
{
	u32 magic;          /* STAGE1_HANDOFF_MAGIC ("SNH1") */
	u32 version;        /* STAGE1_HANDOFF_VERSION (1) */
	u32 chip_id;        /* GP_HIDREV_MAJOR_T210 or GP_HIDREV_MAJOR_T210B01 */
	u32 hw_type;        /* fuse_read_hw_type() */
	u8  is_mariko;      /* 1 if T210B01, 0 if T210 */
	u8  reserved[3];
	u32 stage1_version; /* ipl_ver.version */
	u32 crc32;          /* IEEE 802.3 CRC32 over prior fields */
} stratos_stage1_handoff_t;

#endif /* _STRATOS_STAGE2_ABI_H_ */
