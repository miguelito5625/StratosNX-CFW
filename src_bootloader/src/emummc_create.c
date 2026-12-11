/*
 * StratosNX-CFW Bootloader - Hekate-compatible RAW emuMMC scanner & creator
 *
 * Adapted from CTCaer/hekate (nyx_gui/frontend/fe_emummc_tools.c,
 * gui_emummc_tools.c, and hos/hos.c). GPLv2.
 */
#include <string.h>
#include <stdlib.h>

#include <bdk.h>
#include <libs/fatfs/diskio.h>
#include <libs/fatfs/ff.h>
#include <mem/heap.h>
#include <memory_map.h>
#include <sec/se.h>
#include <sec/se_t210.h>
#include <sec/tsec.h>
#include <soc/fuse.h>
#include <soc/hw_init.h>
#include <soc/timer.h>
#include <storage/emmc.h>
#include <storage/mbr_gpt.h>
#include <storage/nx_emmc_bis.h>
#include <storage/sd.h>
#include <utils/sprintf.h>
#include <utils/util.h>

#include "dock_pd.h"
#include "dp_dock.h"
#include "emummc_cfg.h"
#include "emummc_create.h"

#define EMUMMC_COPY_CHUNK_SECTORS 8192u /* 4 MiB DMA chunks (matches Hekate) */
#define EMUMMC_AU_ALIGN_SECTORS   0x8000u

/* =========================================================================
 * Hekate HOS BIS Key Generation (Erista T210 & Mariko T210B01 up to 23.0.1)
 * ========================================================================= */
enum
{
	HOS_MKEY_VER_100  = 0,
	HOS_MKEY_VER_300  = 1,
	HOS_MKEY_VER_301  = 2,
	HOS_MKEY_VER_400  = 3,
	HOS_MKEY_VER_500  = 4,
	HOS_MKEY_VER_600  = 5,
	HOS_MKEY_VER_620  = 6,
	HOS_MKEY_VER_700  = 7,
	HOS_MKEY_VER_810  = 8,
	HOS_MKEY_VER_900  = 9,
	HOS_MKEY_VER_910  = 10,
	HOS_MKEY_VER_1210 = 11,
	HOS_MKEY_VER_1300 = 12,
	HOS_MKEY_VER_1400 = 13,
	HOS_MKEY_VER_1500 = 14,
	HOS_MKEY_VER_1600 = 15,
	HOS_MKEY_VER_1700 = 16,
	HOS_MKEY_VER_1800 = 17,
	HOS_MKEY_VER_1900 = 18,
	HOS_MKEY_VER_2000 = 19,
	HOS_MKEY_VER_2100 = 20,
	HOS_MKEY_VER_2200 = 21,
	HOS_MKEY_VER_2300 = 22,
	HOS_MKEY_VER_MAX  = HOS_MKEY_VER_2300
};

#define HOS_TSEC_VERSION 4
#define HOS_EKS_MAGIC    0x31534B45u /* "EKS1" */
#define HOS_EKS_TSEC_VER (HOS_MKEY_VER_700 + HOS_TSEC_VERSION)

typedef struct _hos_eks_mbr_t
{
	u32 magic;
	u32 enabled;
	u32 lot0;
	u32 rsvd;
	u8  tsec[SE_KEY_128_SIZE];
	u8  troot[SE_KEY_128_SIZE];
	u8  troot_dev[SE_KEY_128_SIZE];
} hos_eks_mbr_t;

typedef struct _tsec_keys_t
{
	u8 tsec[SE_KEY_128_SIZE];
	u8 tsec_root[SE_KEY_128_SIZE];
	u8 tmp[SE_KEY_128_SIZE];
} tsec_keys_t;

static const u8 s_eks_keyseed_0[SE_KEY_128_SIZE] =
	{ 0xDF, 0x20, 0x6F, 0x59, 0x44, 0x54, 0xEF, 0xDC, 0x70, 0x74, 0x48, 0x3B, 0x0D, 0xED, 0x9F, 0xD3 };

static const u8 s_master_keyseed_retail[SE_KEY_128_SIZE] =
	{ 0xD8, 0xA2, 0x41, 0x0A, 0xC6, 0xC5, 0x90, 0x01, 0xC6, 0x1D, 0x6A, 0x26, 0x7C, 0x51, 0x3F, 0x3C };

static const u8 s_master_kekseed_t210_max[SE_KEY_128_SIZE] =
	{ 0x92, 0xC8, 0x9C, 0x8A, 0x58, 0xE6, 0xE7, 0xB6, 0xE4, 0x27, 0xE2, 0x31, 0xEF, 0x4B, 0xD8, 0x82 }; /* 23.0.0 */

static const u8 s_master_kekseed_t210b01_max[SE_KEY_128_SIZE] =
	{ 0x08, 0x11, 0xF7, 0xE8, 0x76, 0x9E, 0xA3, 0xD5, 0x3A, 0x3D, 0x7A, 0x68, 0x1A, 0x24, 0x2A, 0x99 }; /* 23.0.0 */

static const u8 s_console_keyseed[SE_KEY_128_SIZE] =
	{ 0x4F, 0x02, 0x5F, 0x0E, 0xB6, 0x6D, 0x11, 0x0E, 0xDC, 0x32, 0x7D, 0x41, 0x86, 0xC2, 0xF4, 0x78 };

static const u8 s_console_keyseed_4xx[SE_KEY_128_SIZE] =
	{ 0x0C, 0x91, 0x09, 0xDB, 0x93, 0x93, 0x07, 0x81, 0x07, 0x3C, 0xC4, 0x16, 0x22, 0x7C, 0x6C, 0x28 };

static const u8 s_mkey_vectors[HOS_MKEY_VER_MAX + 1][SE_KEY_128_SIZE] = {
	{ 0x0C, 0xF0, 0x59, 0xAC, 0x85, 0xF6, 0x26, 0x65, 0xE1, 0xE9, 0x19, 0x55, 0xE6, 0xF2, 0x67, 0x3D }, /* 00 */
	{ 0x29, 0x4C, 0x04, 0xC8, 0xEB, 0x10, 0xED, 0x9D, 0x51, 0x64, 0x97, 0xFB, 0xF3, 0x4D, 0x50, 0xDD }, /* 01 */
	{ 0xDE, 0xCF, 0xEB, 0xEB, 0x10, 0xAE, 0x74, 0xD8, 0xAD, 0x7C, 0xF4, 0x9E, 0x62, 0xE0, 0xE8, 0x72 }, /* 02 */
	{ 0x0A, 0x0D, 0xDF, 0x34, 0x22, 0x06, 0x6C, 0xA4, 0xE6, 0xB1, 0xEC, 0x71, 0x85, 0xCA, 0x4E, 0x07 }, /* 03 */
	{ 0x6E, 0x7D, 0x2D, 0xC3, 0x0F, 0x59, 0xC8, 0xFA, 0x87, 0xA8, 0x2E, 0xD5, 0x89, 0x5E, 0xF3, 0xE9 }, /* 04 */
	{ 0xEB, 0xF5, 0x6F, 0x83, 0x61, 0x9E, 0xF8, 0xFA, 0xE0, 0x87, 0xD7, 0xA1, 0x4E, 0x25, 0x36, 0xEE }, /* 05 */
	{ 0x1E, 0x1E, 0x22, 0xC0, 0x5A, 0x33, 0x3C, 0xB9, 0x0B, 0xA9, 0x03, 0x04, 0xBA, 0xDB, 0x07, 0x57 }, /* 06 */
	{ 0xA4, 0xD4, 0x52, 0x6F, 0xD1, 0xE4, 0x36, 0xAA, 0x9F, 0xCB, 0x61, 0x27, 0x1C, 0x67, 0x65, 0x1F }, /* 07 */
	{ 0xEA, 0x60, 0xB3, 0xEA, 0xCE, 0x8F, 0x24, 0x46, 0x7D, 0x33, 0x9C, 0xD1, 0xBC, 0x24, 0x98, 0x29 }, /* 08 */
	{ 0x4D, 0xD9, 0x98, 0x42, 0x45, 0x0D, 0xB1, 0x3C, 0x52, 0x0C, 0x9A, 0x44, 0xBB, 0xAD, 0xAF, 0x80 }, /* 09 */
	{ 0xB8, 0x96, 0x9E, 0x4A, 0x00, 0x0D, 0xD6, 0x28, 0xB3, 0xD1, 0xDB, 0x68, 0x5F, 0xFB, 0xE1, 0x2A }, /* 10 */
	{ 0xC1, 0x8D, 0x16, 0xBB, 0x2A, 0xE4, 0x1D, 0xD4, 0xC2, 0xC1, 0xB6, 0x40, 0x94, 0x35, 0x63, 0x98 }, /* 11 */
	{ 0xA3, 0x24, 0x65, 0x75, 0xEA, 0xCC, 0x6E, 0x8D, 0xFB, 0x5A, 0x16, 0x50, 0x74, 0xD2, 0x15, 0x06 }, /* 12 */
	{ 0x83, 0x67, 0xAF, 0x01, 0xCF, 0x93, 0xA1, 0xAB, 0x80, 0x45, 0xF7, 0x3F, 0x72, 0xFD, 0x3B, 0x38 }, /* 13 */
	{ 0xB1, 0x81, 0xA6, 0x0D, 0x72, 0xC7, 0xEE, 0x15, 0x21, 0xF3, 0xC0, 0xB5, 0x6B, 0x61, 0x6D, 0xE7 }, /* 14 */
	{ 0xAF, 0x11, 0x4C, 0x67, 0x17, 0x7A, 0x52, 0x43, 0xF7, 0x70, 0x2F, 0xC7, 0xEF, 0x81, 0x72, 0x16 }, /* 15 */
	{ 0x25, 0x12, 0x8B, 0xCB, 0xB5, 0x46, 0xA1, 0xF8, 0xE0, 0x52, 0x15, 0xB7, 0x0B, 0x57, 0x00, 0xBD }, /* 16 */
	{ 0x58, 0x15, 0xD2, 0xF6, 0x8A, 0xE8, 0x19, 0xAB, 0xFB, 0x2D, 0x52, 0x9D, 0xE7, 0x55, 0xF3, 0x93 }, /* 17 */
	{ 0x4A, 0x01, 0x3B, 0xC7, 0x44, 0x6E, 0x45, 0xBD, 0xE6, 0x5E, 0x2B, 0xEC, 0x07, 0x37, 0x52, 0x86 }, /* 18 */
	{ 0x97, 0xE4, 0x11, 0xAB, 0x22, 0x72, 0x1A, 0x1F, 0x70, 0x5C, 0x00, 0xB3, 0x96, 0x30, 0x05, 0x28 }, /* 19 */
	{ 0xF7, 0x92, 0xC0, 0xEC, 0xF3, 0xA4, 0x8C, 0xB7, 0x0D, 0xB3, 0xF3, 0xAB, 0x10, 0x9B, 0x18, 0xBA }, /* 20 */
	{ 0x14, 0xCB, 0x60, 0x29, 0x3D, 0xE0, 0xFB, 0xF2, 0x5B, 0x60, 0xB6, 0xC5, 0x2E, 0x77, 0x8F, 0x98 }, /* 21 */
	{ 0x26, 0x87, 0xDF, 0x21, 0x44, 0xD4, 0x5F, 0x4E, 0x61, 0x03, 0x9E, 0xF3, 0x40, 0x04, 0xC3, 0x87 }, /* 22 */
};

static const u8 s_new_console_keyseed[HOS_MKEY_VER_MAX - HOS_MKEY_VER_400 + 1][SE_KEY_128_SIZE] = {
	{ 0x8B, 0x4E, 0x1C, 0x22, 0x42, 0x07, 0xC8, 0x73, 0x56, 0x94, 0x08, 0x8B, 0xCC, 0x47, 0x0F, 0x5D }, /* 4.x */
	{ 0x6C, 0xEF, 0xC6, 0x27, 0x8B, 0xEC, 0x8A, 0x91, 0x99, 0xAB, 0x24, 0xAC, 0x4F, 0x1C, 0x8F, 0x1C }, /* 5.x */
	{ 0x70, 0x08, 0x1B, 0x97, 0x44, 0x64, 0xF8, 0x91, 0x54, 0x9D, 0xC6, 0x84, 0x8F, 0x1A, 0xB2, 0xE4 }, /* 6.x */
	{ 0x8E, 0x09, 0x1F, 0x7A, 0xBB, 0xCA, 0x6A, 0xFB, 0xB8, 0x9B, 0xD5, 0xC1, 0x25, 0x9C, 0xA9, 0x17 }, /* 6.2 */
	{ 0x8F, 0x77, 0x5A, 0x96, 0xB0, 0x94, 0xFD, 0x8D, 0x28, 0xE4, 0x19, 0xC8, 0x16, 0x1C, 0xDB, 0x3D }, /* 7.0 */
	{ 0x67, 0x62, 0xD4, 0x8E, 0x55, 0xCF, 0xFF, 0x41, 0x31, 0x15, 0x3B, 0x24, 0x0C, 0x7C, 0x07, 0xAE }, /* 8.1 */
	{ 0x4A, 0xC3, 0x4E, 0x14, 0x8B, 0x96, 0x4A, 0xD5, 0xD4, 0x99, 0x73, 0xC4, 0x45, 0xAB, 0x8B, 0x49 }, /* 9.0 */
	{ 0x14, 0xB8, 0x74, 0x12, 0xCB, 0xBD, 0x0B, 0x8F, 0x20, 0xFB, 0x30, 0xDA, 0x27, 0xE4, 0x58, 0x94 }, /* 9.1 */
	{ 0xAA, 0xFD, 0xBC, 0xBB, 0x25, 0xC3, 0xA4, 0xEF, 0xE3, 0xEE, 0x58, 0x53, 0xB7, 0xF8, 0xDD, 0xD6 }, /* 12.1 */
	{ 0xE4, 0xF3, 0x45, 0x6F, 0x18, 0xA1, 0x89, 0xF8, 0xDA, 0x4C, 0x64, 0x75, 0x68, 0xE6, 0xBD, 0x4F }, /* 13.0 */
	{ 0x5B, 0x94, 0x63, 0xF7, 0xAD, 0x96, 0x1B, 0xA6, 0x23, 0x30, 0x06, 0x4D, 0x01, 0xE4, 0xCE, 0x1D }, /* 14.0 */
	{ 0x5E, 0xC9, 0xC5, 0x0A, 0xD0, 0x5F, 0x8B, 0x7B, 0xA7, 0x39, 0xEA, 0xBC, 0x60, 0x0F, 0x74, 0xE6 }, /* 15.0 */
	{ 0xEA, 0x90, 0x6E, 0xA8, 0xAE, 0x92, 0x99, 0x64, 0x36, 0xC1, 0xF3, 0x1C, 0xC6, 0x32, 0x83, 0x8C }, /* 16.0 */
	{ 0xDA, 0xB9, 0xD6, 0x77, 0x52, 0x2D, 0x1F, 0x78, 0x73, 0xC9, 0x98, 0x5B, 0x06, 0xFE, 0xA0, 0x52 }, /* 17.0 */
	{ 0x14, 0xF5, 0xA5, 0xD0, 0x73, 0x6D, 0x44, 0x80, 0x5F, 0x31, 0x5A, 0x8F, 0x1E, 0xD4, 0x0D, 0x63 }, /* 18.0 */
	{ 0x07, 0x38, 0x9A, 0xEC, 0x9C, 0xBD, 0x50, 0x4A, 0x4C, 0x1F, 0x04, 0xDA, 0x40, 0x68, 0x29, 0xE3 }, /* 19.0 */
	{ 0xA3, 0x6B, 0x0A, 0xB5, 0x6F, 0x57, 0x4C, 0x5E, 0x00, 0xFD, 0x56, 0x21, 0xF5, 0x06, 0x6B, 0xD1 }, /* 20.0 */
	{ 0xF9, 0x62, 0x05, 0x99, 0xE0, 0xB9, 0xA6, 0x9B, 0x9D, 0xAA, 0xB4, 0x12, 0x0B, 0x0F, 0xF5, 0x8F }, /* 21.0 */
	{ 0xF8, 0xF4, 0x22, 0xA4, 0x34, 0xAE, 0x0E, 0x0C, 0x4D, 0x5C, 0x5B, 0xA1, 0x1B, 0x46, 0x1C, 0x78 }, /* 22.0 */
	{ 0x95, 0xC1, 0xAC, 0xB7, 0xB2, 0xCA, 0x9B, 0x8C, 0xD5, 0xEA, 0x40, 0xD9, 0x9C, 0xD2, 0x7C, 0x47 }, /* 23.0 */
};

static const u8 s_new_console_kekseed[HOS_MKEY_VER_MAX - HOS_MKEY_VER_400 + 1][SE_KEY_128_SIZE] = {
	{ 0x88, 0x62, 0x34, 0x6E, 0xFA, 0xF7, 0xD8, 0x3F, 0xE1, 0x30, 0x39, 0x50, 0xF0, 0xB7, 0x5D, 0x5D }, /* 4.x */
	{ 0x06, 0x1E, 0x7B, 0xE9, 0x6D, 0x47, 0x8C, 0x77, 0xC5, 0xC8, 0xE7, 0x94, 0x9A, 0xA8, 0x5F, 0x2E }, /* 5.x */
	{ 0x99, 0xFA, 0x98, 0xBD, 0x15, 0x1C, 0x72, 0xFD, 0x7D, 0x9A, 0xD5, 0x41, 0x00, 0xFD, 0xB2, 0xEF }, /* 6.x */
	{ 0x81, 0x3C, 0x6C, 0xBF, 0x5D, 0x21, 0xDE, 0x77, 0x20, 0xD9, 0x6C, 0xE3, 0x22, 0x06, 0xAE, 0xBB }, /* 6.2 */
	{ 0x86, 0x61, 0xB0, 0x16, 0xFA, 0x7A, 0x9A, 0xEA, 0xF6, 0xF5, 0xBE, 0x1A, 0x13, 0x5B, 0x6D, 0x9E }, /* 7.0 */
	{ 0xA6, 0x81, 0x71, 0xE7, 0xB5, 0x23, 0x74, 0xB0, 0x39, 0x8C, 0xB7, 0xFF, 0xA0, 0x62, 0x9F, 0x8D }, /* 8.1 */
	{ 0x03, 0xE7, 0xEB, 0x43, 0x1B, 0xCF, 0x5F, 0xB5, 0xED, 0xDC, 0x97, 0xAE, 0x21, 0x8D, 0x19, 0xED }, /* 9.0 */
	{ 0xCE, 0xFE, 0x41, 0x0F, 0x46, 0x9A, 0x30, 0xD6, 0xF2, 0xE9, 0x0C, 0x6B, 0xB7, 0x15, 0x91, 0x36 }, /* 9.1 */
	{ 0xC2, 0x65, 0x34, 0x6E, 0xC7, 0xC6, 0x5D, 0x97, 0x3E, 0x34, 0x5C, 0x6B, 0xB3, 0x7E, 0xC6, 0xE3 }, /* 12.1 */
	{ 0x77, 0x52, 0x92, 0xF0, 0xAA, 0xE3, 0xFB, 0xE0, 0x60, 0x16, 0xB3, 0x78, 0x68, 0x53, 0xF7, 0xA8 }, /* 13.0 */
	{ 0x67, 0xD5, 0xD6, 0x0C, 0x08, 0xF5, 0xA3, 0x11, 0xBD, 0x6D, 0x5A, 0xEB, 0x96, 0x24, 0xB0, 0xD2 }, /* 14.0 */
	{ 0x7C, 0x30, 0xED, 0x8B, 0x39, 0x25, 0x2C, 0x08, 0x8F, 0x48, 0xDC, 0x28, 0xE6, 0x1A, 0x6B, 0x49 }, /* 15.0 */
	{ 0xF0, 0xF3, 0xFF, 0x52, 0x75, 0x2F, 0xBA, 0x4D, 0x09, 0x72, 0x30, 0x89, 0xA9, 0xDF, 0xFE, 0x1F }, /* 16.0 */
	{ 0x21, 0xD6, 0x35, 0xF1, 0x0F, 0x7A, 0xF0, 0x5D, 0xDF, 0x79, 0x1C, 0x7A, 0xE4, 0x32, 0x82, 0x9E }, /* 17.0 */
	{ 0xE7, 0x85, 0x8C, 0xA2, 0xF4, 0x49, 0xCB, 0x07, 0xD1, 0x8E, 0x48, 0x1B, 0xE8, 0x1E, 0x28, 0x3B }, /* 18.0 */
	{ 0x9B, 0xA5, 0xFD, 0x74, 0x7F, 0xCD, 0x23, 0xD1, 0xD9, 0xBD, 0x6C, 0x51, 0x72, 0x5F, 0x3D, 0x1F }, /* 19.0 */
	{ 0xDA, 0xFB, 0x61, 0x39, 0x48, 0x2D, 0xC2, 0x7E, 0x0D, 0x8E, 0x8F, 0x98, 0x57, 0x20, 0xB8, 0x15 }, /* 20.0 */
	{ 0x92, 0xBF, 0x37, 0x80, 0x0E, 0x79, 0x56, 0x8C, 0x57, 0x75, 0x72, 0x0A, 0x48, 0xD8, 0x15, 0x39 }, /* 21.0 */
	{ 0xC4, 0x6F, 0x0E, 0x72, 0x43, 0xCE, 0x87, 0xFC, 0x38, 0x95, 0x9B, 0xC9, 0x31, 0x44, 0x97, 0x63 }, /* 22.0 */
	{ 0xA0, 0xC8, 0x44, 0x39, 0x8A, 0x1F, 0xD8, 0x6A, 0x3D, 0x0A, 0x23, 0xFF, 0x43, 0xA6, 0x95, 0x80 }, /* 23.0 */
};

static const u8 s_gen_keyseed[SE_KEY_128_SIZE] =
	{ 0x89, 0x61, 0x5E, 0xE0, 0x5C, 0x31, 0xB6, 0x80, 0x5F, 0xE5, 0x8F, 0x3D, 0xA2, 0x4F, 0x7A, 0xA8 };

static const u8 s_gen_kekseed[SE_KEY_128_SIZE] =
	{ 0x4D, 0x87, 0x09, 0x86, 0xC4, 0x5D, 0x20, 0x72, 0x2F, 0xBA, 0x10, 0x53, 0xDA, 0x92, 0xE8, 0xA9 };

static const u8 s_gen_keyseed_retail[SE_KEY_128_SIZE] =
	{ 0xE2, 0xD6, 0xB8, 0x7A, 0x11, 0x9C, 0xB8, 0x80, 0xE8, 0x22, 0x88, 0x8A, 0x46, 0xFB, 0xA1, 0x95 };

static const u8 s_bis_kekseed[SE_KEY_128_SIZE] =
	{ 0x34, 0xC1, 0xA0, 0xC4, 0x82, 0x58, 0xF8, 0xB4, 0xFA, 0x9E, 0x5E, 0x6A, 0xDA, 0xFC, 0x7E, 0x4F };

static const u8 s_bis_keyseed[6][SE_KEY_128_SIZE] = {
	{ 0xF8, 0x3F, 0x38, 0x6E, 0x2C, 0xD2, 0xCA, 0x32, 0xA8, 0x9A, 0xB9, 0xAA, 0x29, 0xBF, 0xC7, 0x48 }, /* BIS 0 Crypt */
	{ 0x7D, 0x92, 0xB0, 0x3A, 0xA8, 0xBF, 0xDE, 0xE1, 0xA7, 0x4C, 0x3B, 0x6E, 0x35, 0xCB, 0x71, 0x06 }, /* BIS 0 Tweak */
	{ 0x41, 0x00, 0x30, 0x49, 0xDD, 0xCC, 0xC0, 0x65, 0x64, 0x7A, 0x7E, 0xB4, 0x1E, 0xED, 0x9C, 0x5F }, /* BIS 1 Crypt */
	{ 0x44, 0x42, 0x4E, 0xDA, 0xB4, 0x9D, 0xFC, 0xD9, 0x87, 0x77, 0x24, 0x9A, 0xDC, 0x9F, 0x7C, 0xA4 }, /* BIS 1 Tweak */
	{ 0x52, 0xC2, 0xE9, 0xEB, 0x09, 0xE3, 0xEE, 0x29, 0x32, 0xA1, 0x0C, 0x1F, 0xB6, 0xA0, 0x92, 0x6C }, /* BIS 2/3 Crypt */
	{ 0x4D, 0x12, 0xE1, 0x4B, 0x2A, 0x47, 0x4C, 0x1C, 0x09, 0xCB, 0x03, 0x59, 0xF0, 0x15, 0xF4, 0xE4 }, /* BIS 2/3 Tweak */
};

static void _set_err(char *dst, u32 dst_sz, const char *msg)
{
	if (!dst || dst_sz == 0)
		return;
	u32 n = strlen(msg);
	if (n >= dst_sz)
		n = dst_sz - 1;
	memcpy(dst, msg, n);
	dst[n] = '\0';
}

static void _bis_keys_clear(void)
{
	for (u32 i = 0; i < 6; i++)
		se_aes_key_clear(i);
}

static int _sd_mbr_rw_try(u8 *buf, bool write)
{
	for (u32 i = 0; i < 3; i++)
	{
		if (!write)
		{
			if (sdmmc_storage_read(&sd_storage, 0, 1, buf) == 0)
				return 0;
		}
		else
		{
			if (sdmmc_storage_write(&sd_storage, 0, 1, buf) == 0)
				return 0;
		}
		msleep(50);
	}
	return 1;
}

static void _erista_eks_clear_if_invalid(void)
{
	if (hw_get_chip_id() == GP_HIDREV_MAJOR_T210B01)
		return;

	u8 *mbr = (u8 *)malloc(SD_BLOCKSIZE);
	if (!mbr)
		return;

	if (_sd_mbr_rw_try(mbr, false) == 0)
	{
		hos_eks_mbr_t eks;
		memcpy(&eks, mbr + 0x80, sizeof(eks));
		se_aes_crypt_ecb(14, DECRYPT, &eks, &eks, sizeof(eks));
		if (eks.magic == HOS_EKS_MAGIC && eks.lot0 == FUSE(FUSE_OPT_LOT_CODE_0) && eks.enabled)
		{
			eks.enabled = 0;
			se_aes_crypt_ecb(14, ENCRYPT, &eks, &eks, sizeof(eks));
			memcpy(mbr + 0x80, &eks, sizeof(eks));
			_sd_mbr_rw_try(mbr, true);
		}
	}

	free(mbr);
}

static bool _erista_load_or_query_tsec(void)
{
	u8 *mbr = (u8 *)malloc(SD_BLOCKSIZE);
	if (!mbr)
		return false;

	bool have_cached = false;
	hos_eks_mbr_t cached_eks;
	memset(&cached_eks, 0, sizeof(cached_eks));

	if (_sd_mbr_rw_try(mbr, false) == 0)
	{
		memcpy(&cached_eks, mbr + 0x80, sizeof(cached_eks));
		se_aes_crypt_ecb(14, DECRYPT, &cached_eks, &cached_eks, sizeof(cached_eks));
		if (cached_eks.magic == HOS_EKS_MAGIC &&
		    cached_eks.lot0 == FUSE(FUSE_OPT_LOT_CODE_0) &&
		    cached_eks.enabled == HOS_EKS_TSEC_VER)
		{
			have_cached = true;
		}
	}

	if (have_cached)
	{
		se_aes_key_set(12, cached_eks.tsec, SE_KEY_128_SIZE);
		se_aes_key_set(13, cached_eks.troot, SE_KEY_128_SIZE);
		se_aes_key_set(11, cached_eks.troot_dev, SE_KEY_128_SIZE);
		free(mbr);
		return true;
	}

	/* Load Hekate's custom TSEC firmware (bootloader/sys/thk.bin) while SD is mounted. */
	u32 fw_size = 0;
	void *thk_fw = sd_file_read("bootloader/sys/thk.bin", &fw_size);
	if (!thk_fw || fw_size < 0x1F00)
	{
		if (thk_fw)
			free(thk_fw);
		free(mbr);
		return false;
	}

	/* Pause Dock HDMI on Erista while TSEC briefly uses SOR1 registers. */
	bool was_docked = dp_dock_is_active();
	u8   dock_lanes = dock_pd_get_lanes();
	if (was_docked)
		dp_dock_disable();

	tsec_ctxt_t tsec_ctxt;
	memset(&tsec_ctxt, 0, sizeof(tsec_ctxt));
	tsec_ctxt.fw   = thk_fw;
	tsec_ctxt.size = 0x1F00;
	tsec_ctxt.type = TSEC_FW_TYPE_NEW;

	tsec_keys_t tsec_keys;
	memset(&tsec_keys, 0, sizeof(tsec_keys));

	bool ok = false;
	for (u32 retries = 0; retries <= 15; retries++)
	{
		if (tsec_query(&tsec_keys, &tsec_ctxt) >= 0)
		{
			ok = true;
			break;
		}
		memset(&tsec_keys, 0, sizeof(tsec_keys));
	}

	free(thk_fw);

	if (was_docked)
		dp_dock_enable(dock_lanes);

	if (!ok)
	{
		free(mbr);
		return false;
	}

	/* Cache EKS back to SD MBR 0x80 (exact Hekate format) for instant reuse. */
	u8 *keys = (u8 *)zalloc(SZ_8K);
	if (keys && _sd_mbr_rw_try(mbr, false) == 0)
	{
		se_aes_ctx_get_keys(keys + SZ_4K, keys, SE_KEY_128_SIZE);

		hos_eks_mbr_t new_eks;
		memset(&new_eks, 0, sizeof(new_eks));
		new_eks.magic   = HOS_EKS_MAGIC;
		new_eks.enabled = HOS_EKS_TSEC_VER;
		new_eks.lot0    = FUSE(FUSE_OPT_LOT_CODE_0);
		memcpy(new_eks.tsec,      keys + 12 * SE_KEY_128_SIZE, SE_KEY_128_SIZE);
		memcpy(new_eks.troot,     keys + 13 * SE_KEY_128_SIZE, SE_KEY_128_SIZE);
		memcpy(new_eks.troot_dev, keys + 11 * SE_KEY_128_SIZE, SE_KEY_128_SIZE);

		se_aes_crypt_ecb(14, ENCRYPT, &new_eks, &new_eks, sizeof(new_eks));
		memcpy(mbr + 0x80, &new_eks, sizeof(new_eks));
		_sd_mbr_rw_try(mbr, true);
	}
	if (keys)
		free(keys);
	free(mbr);

	return true;
}

static bool _emummc_derive_bis_keys(char *err_msg, u32 err_max)
{
	bool is_mariko = (hw_get_chip_id() == GP_HIDREV_MAJOR_T210B01);
	u32 console_key_slot = 15; /* Only used on pre-4.0 Erista */

	if (is_mariko)
	{
		/* Mariko (T210B01): SBK in slot 14, Mariko KEK in slot 12 (never overwritten). */
		se_aes_unwrap_key(10, 14, s_console_keyseed_4xx);
		se_aes_unwrap_key(7,  12, s_master_kekseed_t210b01_max);
		se_aes_unwrap_key(7,  7,  s_master_keyseed_retail);
	}
	else
	{
		/* Erista (T210): load cached EKS or run Hekate thk.bin TSEC keygen. */
		if (!_erista_load_or_query_tsec())
		{
			_set_err(err_msg, err_max, "Error TSEC/thk.bin (faltan claves Erista)");
			return false;
		}

		u8 tmp[SE_KEY_128_SIZE];
		se_aes_crypt_ecb(12, DECRYPT, tmp, s_eks_keyseed_0, SE_KEY_128_SIZE);
		se_aes_unwrap_key(15, 14, tmp);
		se_aes_unwrap_key(10, 15, s_console_keyseed_4xx);
		se_aes_unwrap_key(15, 15, s_console_keyseed);
		se_aes_unwrap_key(7,  13, s_master_kekseed_t210_max);
		se_aes_unwrap_key(7,  7,  s_master_keyseed_retail);
	}

	/* All Mariko and 4.0+ Erista consoles use new device keygen. */
	u32 keygen_rev = fuse_read_odm_keygen_rev();
	if (keygen_rev)
	{
		if (keygen_rev < (HOS_MKEY_VER_400 + 1))
		{
			_set_err(err_msg, err_max, "Revision keygen no soportada");
			return false;
		}
		keygen_rev -= (HOS_MKEY_VER_400 + 1);
		if (keygen_rev >= ARRAY_SIZE(s_new_console_keyseed))
		{
			_set_err(err_msg, err_max, "Revision keygen fuera de rango");
			return false;
		}

		/* Derive master key 0 in slot 2 by walking down s_mkey_vectors. */
		u8 tmp_mkey[SE_KEY_128_SIZE];
		u32 mkey_idx = ARRAY_SIZE(s_mkey_vectors);
		do
		{
			mkey_idx--;
			se_aes_crypt_ecb(7, DECRYPT, tmp_mkey, s_mkey_vectors[mkey_idx], SE_KEY_128_SIZE);
			for (u32 idx = 0; idx < mkey_idx; idx++)
			{
				se_aes_key_set(2, tmp_mkey, SE_KEY_128_SIZE);
				se_aes_crypt_ecb(2, DECRYPT, tmp_mkey, s_mkey_vectors[mkey_idx - 1 - idx], SE_KEY_128_SIZE);
			}
		} while (memcmp(tmp_mkey, "\x00\x00\x00\x00\x00\x00\x00\x00", 8) != 0 && (mkey_idx - 1));

		/* Derive new device key into slot 1. */
		se_aes_unwrap_key(1, 10, s_new_console_keyseed[keygen_rev]);
		se_aes_crypt_ecb(10, DECRYPT, tmp_mkey, s_new_console_keyseed[keygen_rev], SE_KEY_128_SIZE);
		se_aes_unwrap_key(1, 2, s_new_console_kekseed[keygen_rev]);
		se_aes_unwrap_key(1, 1, tmp_mkey);

		console_key_slot = 1;
	}

	u8 *bis_keys = (u8 *)zalloc(SE_KEY_128_SIZE * 6);
	if (!bis_keys)
	{
		_set_err(err_msg, err_max, "Sin memoria para derivar claves BIS");
		return false;
	}

	/* BIS 0 (PRODINFO / PRODINFOF). */
	se_aes_unwrap_key(2, console_key_slot, s_gen_keyseed_retail);
	se_aes_crypt_ecb(2, DECRYPT, bis_keys + (0 * SE_KEY_128_SIZE), s_bis_keyseed[0], SE_KEY_128_SIZE);
	se_aes_crypt_ecb(2, DECRYPT, bis_keys + (1 * SE_KEY_128_SIZE), s_bis_keyseed[1], SE_KEY_128_SIZE);

	/* Generic KEK for BIS 1/2/3. */
	se_aes_unwrap_key(2, console_key_slot, s_gen_kekseed);
	se_aes_unwrap_key(2, 2, s_bis_kekseed);
	se_aes_unwrap_key(2, 2, s_gen_keyseed);

	/* BIS 1 (SAFE). */
	se_aes_crypt_ecb(2, DECRYPT, bis_keys + (2 * SE_KEY_128_SIZE), s_bis_keyseed[2], SE_KEY_128_SIZE);
	se_aes_crypt_ecb(2, DECRYPT, bis_keys + (3 * SE_KEY_128_SIZE), s_bis_keyseed[3], SE_KEY_128_SIZE);

	/* BIS 2/3 (SYSTEM / USER). */
	se_aes_crypt_ecb(2, DECRYPT, bis_keys + (4 * SE_KEY_128_SIZE), s_bis_keyseed[4], SE_KEY_128_SIZE);
	se_aes_crypt_ecb(2, DECRYPT, bis_keys + (5 * SE_KEY_128_SIZE), s_bis_keyseed[5], SE_KEY_128_SIZE);

	_bis_keys_clear();
	for (u32 i = 0; i < 6; i++)
		se_aes_key_set(i, bis_keys + (i * SE_KEY_128_SIZE), SE_KEY_128_SIZE);

	free(bis_keys);

	/* Validate BIS keys by decrypting CAL0 from PRODINFO on internal eMMC. */
	u8 *cal0_buff = (u8 *)malloc(SZ_64K);
	if (!cal0_buff)
	{
		_bis_keys_clear();
		_set_err(err_msg, err_max, "Sin memoria para validar CAL0");
		return false;
	}

	emmc_set_partition(EMMC_GPP);
	LIST_INIT(gpt);
	emmc_gpt_parse(&gpt);
	emmc_part_t *cal0_part = emmc_part_find(&gpt, "PRODINFO");

	bool cal0_ok = false;
	if (cal0_part)
	{
		nx_emmc_bis_init(cal0_part, false, 0);
		if (nx_emmc_bis_read(0, 0x40, cal0_buff) == 0)
		{
			nx_emmc_cal0_t *cal0 = (nx_emmc_cal0_t *)cal0_buff;
			cal0_ok = (memcmp(&cal0->magic, "CAL0", 4) == 0);
		}
		nx_emmc_bis_end();
	}

	emmc_gpt_free(&gpt);
	free(cal0_buff);

	if (!cal0_ok)
	{
		_bis_keys_clear();
		_erista_eks_clear_if_invalid();
		_set_err(err_msg, err_max, "Fallo la validacion de claves BIS (CAL0)");
		return false;
	}

	return true;
}

/* =========================================================================
 * MicroSD Partition & Unallocated Space Scanner
 * ========================================================================= */
static const char *_detect_formatted_fs(u32 part_start, u8 *sec_buf)
{
	if (sdmmc_storage_read(&sd_storage, part_start, 1, sec_buf) == 0)
	{
		if (sec_buf[510] == 0x55 && sec_buf[511] == 0xAA)
		{
			if (memcmp(sec_buf + 3, "EXFAT   ", 8) == 0)
				return "exFAT";
			if (memcmp(sec_buf + 3, "NTFS    ", 8) == 0)
				return "NTFS";
			if (memcmp(sec_buf + 0x52, "FAT32", 5) == 0)
				return "FAT32";
			if (memcmp(sec_buf + 0x36, "FAT", 3) == 0)
				return "FAT";
		}
	}

	/* Check Linux ext2/3/4 superblock magic (0xEF53 at byte offset 0x438 = sector +2, off 0x38). */
	if (part_start + 2 < sd_storage.sec_cnt &&
	    sdmmc_storage_read(&sd_storage, part_start + 2, 1, sec_buf) == 0)
	{
		if (sec_buf[0x38] == 0x53 && sec_buf[0x39] == 0xEF)
			return "ext2/3/4";
	}

	return NULL;
}

static bool _has_prev_raw_emummc(u32 part_start, u32 part_size, u8 *sec_buf)
{
	if (part_size <= 0xC002u)
		return false;
	u32 lba = part_start + 0xC001u;
	if (lba >= sd_storage.sec_cnt)
		return false;
	if (sdmmc_storage_read(&sd_storage, lba, 1, sec_buf) == 0)
		return (memcmp(sec_buf, "EFI PART", 8) == 0);
	return false;
}

bool emummc_scan_partitions(emummc_scan_result_t *out)
{
	memset(out, 0, sizeof(*out));

	if (sd_mount() != 0)
	{
		_set_err(out->err_msg, sizeof(out->err_msg), "No se pudo montar la microSD");
		return false;
	}
	out->sd_ok = true;
	out->sd_total_sct = sd_storage.sec_cnt;

	if (emmc_initialize(false) != 0)
	{
		_set_err(out->err_msg, sizeof(out->err_msg), "No se pudo inicializar la eMMC interna");
		return false;
	}
	emmc_set_partition(EMMC_GPP);
	out->emmc_ok = true;
	out->emmc_total_sct = emmc_storage.sec_cnt;
	out->emmc_size_safe = emmc_storage.sec_cnt + EMUMMC_OVERHEAD_SECTORS;
	emmc_end();

	mbr_t *mbr = (mbr_t *)malloc(sizeof(mbr_t));
	u8 *sec_buf = (u8 *)malloc(SD_BLOCKSIZE);
	if (!mbr || !sec_buf)
	{
		if (mbr) free(mbr);
		if (sec_buf) free(sec_buf);
		_set_err(out->err_msg, sizeof(out->err_msg), "Sin memoria al leer tabla MBR");
		return false;
	}

	if (sdmmc_storage_read(&sd_storage, 0, 1, mbr) != 0)
	{
		free(mbr);
		free(sec_buf);
		_set_err(out->err_msg, sizeof(out->err_msg), "Error leyendo MBR (sector 0) de la SD");
		return false;
	}

	/* Detect pure GPT disk (protective MBR 0xEE in slot 0 and no other MBR partitions). */
	if (mbr->partitions[0].type == 0xEE &&
	    mbr->partitions[1].size_sct == 0 &&
	    mbr->partitions[2].size_sct == 0 &&
	    mbr->partitions[3].size_sct == 0)
	{
		out->is_pure_gpt = true;
		free(mbr);
		free(sec_buf);
		return true;
	}

	bool has_gpt_protective = false;
	u8   free_mbr_slot = 0;
	u32  stratos_lba = sd_fs.volbase;

	/* Track used intervals for unallocated gap detection. */
	u32 used_start[4];
	u32 used_end[4];
	u32 used_cnt = 0;

	for (u32 i = 0; i < 4; i++)
	{
		u32 p_start = mbr->partitions[i].start_sct;
		u32 p_size  = mbr->partitions[i].size_sct;
		u8  p_type  = mbr->partitions[i].type;

		if (p_type == 0xEE)
			has_gpt_protective = true;

		if (p_size == 0 && p_type == 0)
		{
			if (i >= 1 && free_mbr_slot == 0)
				free_mbr_slot = (u8)i;
			continue;
		}

		if (p_size > 0)
		{
			u64 end64 = (u64)p_start + (u64)p_size;
			used_start[used_cnt] = p_start;
			used_end[used_cnt]   = (end64 > (u64)out->sd_total_sct) ? out->sd_total_sct : (u32)end64;
			used_cnt++;
		}

		if (out->count >= EMUMMC_MAX_CANDIDATES)
			continue;

		emummc_part_candidate_t *c = &out->items[out->count++];
		memset(c, 0, sizeof(*c));
		c->mbr_idx        = (u8)i;
		c->part_type      = p_type;
		c->is_unallocated = false;
		c->start_sct      = p_start;
		c->size_sct       = p_size;
		s_printf(c->title, "PART %d", (int)i);

		bool is_stratos = (i == 0) ||
		                  (p_start == stratos_lba) ||
		                  (stratos_lba >= p_start && (u64)stratos_lba < (u64)p_start + (u64)p_size);

		if (is_stratos)
		{
			c->selectable = false;
			c->kind       = EMUMMC_CAND_PROTECTED;
			_set_err(c->status, sizeof(c->status), "StratosNX (Protegida)");
		}
		else if (p_type == 0xEE)
		{
			c->selectable = false;
			c->kind       = EMUMMC_CAND_PROTECTED;
			_set_err(c->status, sizeof(c->status), "GPT / Android (Protegida)");
		}
		else if (p_type == 0x83)
		{
			c->selectable = false;
			c->kind       = EMUMMC_CAND_PROTECTED;
			_set_err(c->status, sizeof(c->status), "Linux (Protegida)");
		}
		else if (p_type == 0x05 || p_type == 0x0F || p_type == 0xFF)
		{
			c->selectable = false;
			c->kind       = EMUMMC_CAND_INVALID;
			_set_err(c->status, sizeof(c->status), "Tipo MBR no soportado");
		}
		else if (p_start <= EMUMMC_PROTECTIVE_SECTORS ||
		         (u64)p_start + (u64)p_size > (u64)out->sd_total_sct)
		{
			c->selectable = false;
			c->kind       = EMUMMC_CAND_INVALID;
			_set_err(c->status, sizeof(c->status), "Rango LBA invalido");
		}
		else
		{
			const char *fs_name = _detect_formatted_fs(p_start, sec_buf);
			if (fs_name)
			{
				c->selectable = false;
				c->kind       = EMUMMC_CAND_FORMATTED;
				s_printf(c->status, "Formateada (%s) - No valida", fs_name);
			}
			else if (p_size < EMUMMC_MIN_PART_SECTORS)
			{
				c->selectable = false;
				c->kind       = EMUMMC_CAND_TOO_SMALL;
				_set_err(c->status, sizeof(c->status), "Sin formato (< 10 GB)");
			}
			else
			{
				c->has_prev_emummc = _has_prev_raw_emummc(p_start, p_size, sec_buf);
				c->selectable = true;
				out->selectable_count++;

				if (p_size >= out->emmc_size_safe)
				{
					c->resized_cnt = 0;
					c->kind        = EMUMMC_CAND_VALID_FULL;
					_set_err(c->status, sizeof(c->status),
					         c->has_prev_emummc ? "Sin formato - FULL (prev. emuMMC)"
					                            : "Sin formato - FULL (Completa)");
				}
				else
				{
					c->resized_cnt = p_size - EMUMMC_OVERHEAD_SECTORS;
					c->kind        = EMUMMC_CAND_VALID_RESIZED;
					_set_err(c->status, sizeof(c->status),
					         c->has_prev_emummc ? "Sin formato - Redim. (prev. emuMMC)"
					                            : "Sin formato - Redimensionada");
				}
			}
		}
	}

	/* Scan unallocated space if pure MBR (no 0xEE) and at least one MBR slot 1..3 is free. */
	if (!has_gpt_protective && free_mbr_slot != 0 && out->count < EMUMMC_MAX_CANDIDATES)
	{
		/* Sort used intervals by start LBA. */
		for (u32 a = 0; a < used_cnt; a++)
		{
			for (u32 b = a + 1; b < used_cnt; b++)
			{
				if (used_start[b] < used_start[a])
				{
					u32 ts = used_start[a], te = used_end[a];
					used_start[a] = used_start[b]; used_end[a] = used_end[b];
					used_start[b] = ts;            used_end[b] = te;
				}
			}
		}

		u32 best_start = 0;
		u32 best_size  = 0;
		u32 cursor     = EMUMMC_AU_ALIGN_SECTORS;

		for (u32 i = 0; i <= used_cnt; i++)
		{
			u32 gap_end = (i < used_cnt) ? used_start[i] : out->sd_total_sct;
			if (gap_end > cursor)
			{
				u32 a_start = ALIGN(cursor, EMUMMC_AU_ALIGN_SECTORS);
				u32 a_end   = (gap_end >= out->sd_total_sct && out->sd_total_sct > 0x800u)
				              ? (out->sd_total_sct - 0x800u) : gap_end;
				if (a_end > a_start)
				{
					u32 a_size = ALIGN_DOWN(a_end - a_start, 0x800u);
					if (a_size > best_size)
					{
						best_start = a_start;
						best_size  = a_size;
					}
				}
			}
			if (i < used_cnt && used_end[i] > cursor)
				cursor = used_end[i];
		}

		/* Only display unallocated gap if meaningful (>= 512 MiB). */
		if (best_size >= 0x100000u)
		{
			emummc_part_candidate_t *c = &out->items[out->count++];
			memset(c, 0, sizeof(*c));
			c->mbr_idx        = free_mbr_slot;
			c->part_type      = 0x00;
			c->is_unallocated = true;
			c->start_sct      = best_start;
			c->size_sct       = best_size;
			_set_err(c->title, sizeof(c->title), "SIN ASIG.");

			if (best_size < EMUMMC_MIN_PART_SECTORS)
			{
				c->selectable = false;
				c->kind       = EMUMMC_CAND_TOO_SMALL;
				_set_err(c->status, sizeof(c->status), "Sin asignar (< 10 GB)");
			}
			else
			{
				c->selectable = true;
				out->selectable_count++;

				if (best_size >= out->emmc_size_safe)
				{
					c->resized_cnt = 0;
					c->kind        = EMUMMC_CAND_VALID_FULL;
					s_printf(c->status, "Sin asignar - FULL (Part %d)", (int)free_mbr_slot);
				}
				else
				{
					c->resized_cnt = best_size - EMUMMC_OVERHEAD_SECTORS;
					c->kind        = EMUMMC_CAND_VALID_RESIZED;
					s_printf(c->status, "Sin asignar - Redim. (Part %d)", (int)free_mbr_slot);
				}
			}
		}
	}

	free(mbr);
	free(sec_buf);
	return true;
}

/* =========================================================================
 * Raw emuMMC Creation Engine (Exact Hekate fe_emummc_tools.c procedure)
 * ========================================================================= */
static bool _emit_progress(emummc_progress_cb_t cb, void *cb_ctx,
                           emummc_step_t step, u32 pct,
                           u32 copied_sct, u32 total_sct,
                           u32 t0_ms, bool is_resized, const char *detail)
{
	if (!cb)
		return true;

	emummc_progress_t p;
	memset(&p, 0, sizeof(p));
	p.step        = step;
	p.overall_pct = pct > 100u ? 100u : pct;
	p.copied_mb   = copied_sct >> 11;
	p.total_mb    = total_sct >> 11;
	p.elapsed_ms  = get_tmr_ms() - t0_ms;
	p.is_resized  = is_resized;
	if (p.elapsed_ms >= 250u && copied_sct > 0)
	{
		/* KB/s = (copied_sct * 512 / 1024) * 1000 / elapsed_ms = copied_sct * 500 / elapsed_ms */
		p.speed_kbs = (u32)(((u64)copied_sct * 500ull) / (u64)p.elapsed_ms);
	}
	if (detail)
		_set_err(p.detail, sizeof(p.detail), detail);

	return cb(&p, cb_ctx);
}

static bool _sd_write_retry(u32 lba, u32 num, void *buf)
{
	for (u32 tries = 0; tries < 3; tries++)
	{
		if (sdmmc_storage_write(&sd_storage, lba, num, buf) == 0)
			return true;
		msleep(150);
	}
	return false;
}

static bool _emmc_read_retry(u32 lba, u32 num, void *buf)
{
	for (u32 tries = 0; tries < 3; tries++)
	{
		if (sdmmc_storage_read(&emmc_storage, lba, num, buf) == 0)
			return true;
		msleep(150);
	}
	return false;
}

static int _copy_emmc_range_to_sd(u32 emmc_lba_start, u32 sd_lba_start, u32 count,
                                  emummc_step_t step, const char *label,
                                  u32 *io_done_sct, u32 grand_total_sct, u32 max_copy_pct,
                                  u32 t0_ms, bool is_resized,
                                  emummc_progress_cb_t cb, void *cb_ctx,
                                  char *err_msg, u32 err_max)
{
	u8 *buf = (u8 *)MIXD_BUF_ALIGNED;
	u32 lba_curr = emmc_lba_start;
	u32 sd_curr  = sd_lba_start;
	u32 remain   = count;
	u32 last_ui_ms = 0;

	while (remain > 0)
	{
		u32 num = MIN(remain, EMUMMC_COPY_CHUNK_SECTORS);

		if (!_emmc_read_retry(lba_curr, num, buf))
		{
			s_printf(err_msg, "Error leyendo eMMC en LBA 0x%08X", lba_curr);
			return -1;
		}

		if (!_sd_write_retry(sd_curr, num, buf))
		{
			s_printf(err_msg, "Error escribiendo SD en LBA 0x%08X", sd_curr);
			return -1;
		}

		lba_curr      += num;
		sd_curr       += num;
		remain        -= num;
		*io_done_sct  += num;

		u32 now = get_tmr_ms();
		if (remain == 0 || (now - last_ui_ms) >= 120u)
		{
			last_ui_ms = now;
			u32 pct = grand_total_sct
			          ? (u32)(((u64)(*io_done_sct) * (u64)max_copy_pct) / (u64)grand_total_sct)
			          : max_copy_pct;
			if (!_emit_progress(cb, cb_ctx, step, pct, *io_done_sct, grand_total_sct,
			                    t0_ms, is_resized, label))
			{
				_set_err(err_msg, err_max, "Creacion cancelada por el usuario");
				return 1; /* Cancelled */
			}
		}
	}

	return 0;
}

static bool _update_sd_mbr_entry(const emummc_part_candidate_t *cand, char *err_msg, u32 err_max)
{
	mbr_t *mbr = (mbr_t *)malloc(sizeof(mbr_t));
	if (!mbr)
	{
		_set_err(err_msg, err_max, "Sin memoria para actualizar MBR");
		return false;
	}

	if (_sd_mbr_rw_try((u8 *)mbr, false) != 0)
	{
		free(mbr);
		_set_err(err_msg, err_max, "Error leyendo MBR de la SD");
		return false;
	}

	mbr_part_t *p = &mbr->partitions[cand->mbr_idx];
	if (cand->is_unallocated)
	{
		memset(p, 0, sizeof(*p));
		p->status               = 0x00;
		p->start_sct_chs.head   = 0xFE;
		p->start_sct_chs.sector = 0xFF;
		p->start_sct_chs.cylinder = 0xFF;
		p->type                 = 0xE0;
		p->end_sct_chs.head     = 0xFE;
		p->end_sct_chs.sector   = 0xFF;
		p->end_sct_chs.cylinder = 0xFF;
		p->start_sct            = cand->start_sct;
		p->size_sct             = cand->size_sct;
		mbr->boot_signature     = 0xAA55;
	}
	else
	{
		p->type = 0xE0;
	}

	bool ok = (_sd_mbr_rw_try((u8 *)mbr, true) == 0);
	free(mbr);

	if (!ok)
		_set_err(err_msg, err_max, "Error escribiendo MBR (0xE0) en la SD");

	return ok;
}

bool emummc_create_raw(const emummc_part_candidate_t *cand,
                       emummc_progress_cb_t cb, void *cb_ctx,
                       emummc_create_result_t *out_res)
{
	memset(out_res, 0, sizeof(*out_res));

	if (!cand || !cand->selectable || cand->mbr_idx < 1 || cand->mbr_idx > 3 ||
	    cand->start_sct <= EMUMMC_PROTECTIVE_SECTORS ||
	    cand->size_sct < EMUMMC_MIN_PART_SECTORS)
	{
		_set_err(out_res->err_msg, sizeof(out_res->err_msg), "Particion seleccionada invalida");
		return false;
	}

	if (sd_mount() != 0)
	{
		_set_err(out_res->err_msg, sizeof(out_res->err_msg), "No se pudo montar la microSD");
		return false;
	}

	u32 t0_ms = get_tmr_ms();
	bool emmc_open = false;
	bool bis_loaded = false;
	bool sd_was_unmounted = false;

	if (emmc_initialize(false) != 0)
	{
		_set_err(out_res->err_msg, sizeof(out_res->err_msg), "No se pudo inicializar la eMMC interna");
		return false;
	}
	emmc_open = true;
	emmc_set_partition(EMMC_GPP);

	u32 emmc_gpp_sct   = emmc_storage.sec_cnt;
	u32 emmc_size_safe = emmc_gpp_sct + EMUMMC_OVERHEAD_SECTORS;
	u32 resized_count  = (cand->size_sct >= emmc_size_safe) ? 0u : (cand->size_sct - EMUMMC_OVERHEAD_SECTORS);
	bool is_resized    = (resized_count != 0);
	u32 sector_start   = cand->start_sct + EMUMMC_PROTECTIVE_SECTORS;
	u32 gpp_sd_lba     = sector_start + (EMUMMC_BOOT_SECTORS * 2u); /* +0x4000 */

	out_res->part_idx     = cand->mbr_idx;
	out_res->sector_start = sector_start;
	out_res->is_resized   = is_resized;
	out_res->emummc_mb    = is_resized ? (resized_count >> 11) : (emmc_gpp_sct >> 11);
	s_printf(out_res->path, "emuMMC/RAW%d", (int)cand->mbr_idx);

	u32 user_offset = 0;
	if (is_resized)
	{
		if (!_emit_progress(cb, cb_ctx, EMUMMC_STEP_INIT, 0, 0, 0, t0_ms, true,
		                    "Analizando GPT y derivando claves BIS..."))
		{
			out_res->cancelled = true;
			_set_err(out_res->err_msg, sizeof(out_res->err_msg), "Creacion cancelada por el usuario");
			goto cleanup;
		}

		LIST_INIT(gpt_parsed);
		emmc_gpt_parse(&gpt_parsed);
		emmc_part_t *user_part = emmc_part_find(&gpt_parsed, "USER");
		if (user_part)
			user_offset = user_part->lba_start;
		emmc_gpt_free(&gpt_parsed);

		if (user_offset == 0 || resized_count <= user_offset + 0x200000u || resized_count >= emmc_gpp_sct)
		{
			_set_err(out_res->err_msg, sizeof(out_res->err_msg),
			         "No se pudo calcular la particion USER de eMMC");
			goto cleanup;
		}

		/* Derive & verify BIS keys BEFORE writing anything to the SD card! */
		if (!_emummc_derive_bis_keys(out_res->err_msg, sizeof(out_res->err_msg)))
			goto cleanup;
		bis_loaded = true;
	}
	else
	{
		if (!_emit_progress(cb, cb_ctx, EMUMMC_STEP_INIT, 0, 0, 0, t0_ms, false,
		                    "Inicializando eMMC para copia completa..."))
		{
			out_res->cancelled = true;
			_set_err(out_res->err_msg, sizeof(out_res->err_msg), "Creacion cancelada por el usuario");
			goto cleanup;
		}
	}

	u32 gpp_copy_sct   = is_resized ? user_offset : emmc_gpp_sct;
	u32 grand_total    = EMUMMC_PROTECTIVE_SECTORS + (EMUMMC_BOOT_SECTORS * 2u) + gpp_copy_sct;
	u32 done_sct       = 0;
	u32 max_copy_pct   = is_resized ? 93u : 97u;

	/* Unmount FatFs while keeping sd_storage active for clean raw sector I/O. */
	sd_unmount();
	sd_was_unmounted = true;

	/* Step 1: Clear 16 MiB protective offset (part_start .. part_start + 0x7FFF). */
	if (!_emit_progress(cb, cb_ctx, EMUMMC_STEP_CLEAR_HDR, 0, done_sct, grand_total,
	                    t0_ms, is_resized, "Limpiando cabecera de seguridad (16 MB)..."))
	{
		out_res->cancelled = true;
		_set_err(out_res->err_msg, sizeof(out_res->err_msg), "Creacion cancelada por el usuario");
		goto cleanup;
	}

	u8 *buf = (u8 *)MIXD_BUF_ALIGNED;
	memset(buf, 0, EMUMMC_COPY_CHUNK_SECTORS * SD_BLOCKSIZE);
	for (u32 off = 0; off < EMUMMC_PROTECTIVE_SECTORS; off += EMUMMC_COPY_CHUNK_SECTORS)
	{
		u32 chunk = MIN(EMUMMC_PROTECTIVE_SECTORS - off, EMUMMC_COPY_CHUNK_SECTORS);
		if (!_sd_write_retry(cand->start_sct + off, chunk, buf))
		{
			_set_err(out_res->err_msg, sizeof(out_res->err_msg), "Error limpiando cabecera 16 MB en SD");
			goto cleanup;
		}
		done_sct += chunk;
		u32 pct = (u32)(((u64)done_sct * (u64)max_copy_pct) / (u64)grand_total);
		if (!_emit_progress(cb, cb_ctx, EMUMMC_STEP_CLEAR_HDR, pct, done_sct, grand_total,
		                    t0_ms, is_resized, "Limpiando cabecera de seguridad (16 MB)..."))
		{
			out_res->cancelled = true;
			_set_err(out_res->err_msg, sizeof(out_res->err_msg), "Creacion cancelada por el usuario");
			goto cleanup;
		}
	}

	/* Step 2: Copy BOOT0 (4 MiB) -> sector_start + 0x0000. */
	emmc_set_partition(EMMC_BOOT0);
	int c_res = _copy_emmc_range_to_sd(0, sector_start, EMUMMC_BOOT_SECTORS,
	                                   EMUMMC_STEP_BOOT0, "Copiando BOOT0 (4 MB)...",
	                                   &done_sct, grand_total, max_copy_pct,
	                                   t0_ms, is_resized, cb, cb_ctx,
	                                   out_res->err_msg, sizeof(out_res->err_msg));
	if (c_res != 0)
	{
		if (c_res == 1) out_res->cancelled = true;
		goto cleanup;
	}

	/* Step 3: Copy BOOT1 (4 MiB) -> sector_start + 0x2000. */
	emmc_set_partition(EMMC_BOOT1);
	c_res = _copy_emmc_range_to_sd(0, sector_start + EMUMMC_BOOT_SECTORS, EMUMMC_BOOT_SECTORS,
	                               EMUMMC_STEP_BOOT1, "Copiando BOOT1 (4 MB)...",
	                               &done_sct, grand_total, max_copy_pct,
	                               t0_ms, is_resized, cb, cb_ctx,
	                               out_res->err_msg, sizeof(out_res->err_msg));
	if (c_res != 0)
	{
		if (c_res == 1) out_res->cancelled = true;
		goto cleanup;
	}

	/* Step 4: Copy GPP (full or up to USER start if resized) -> sector_start + 0x4000. */
	emmc_set_partition(EMMC_GPP);
	c_res = _copy_emmc_range_to_sd(0, gpp_sd_lba, gpp_copy_sct,
	                               EMUMMC_STEP_GPP,
	                               is_resized ? "Copiando GPP del sistema (hasta USER)..."
	                                          : "Copiando GPP completo de eMMC...",
	                               &done_sct, grand_total, max_copy_pct,
	                               t0_ms, is_resized, cb, cb_ctx,
	                               out_res->err_msg, sizeof(out_res->err_msg));
	if (c_res != 0)
	{
		if (c_res == 1) out_res->cancelled = true;
		goto cleanup;
	}

	/* Step 5 (Resized only): Format encrypted USER FAT32 (PRF2SAFE) + rewrite GPT & MBR + clear NAND patrol. */
	if (is_resized)
	{
		_emit_progress(cb, cb_ctx, EMUMMC_STEP_FORMAT_USER, 94u, done_sct, grand_total,
		               t0_ms, true, "Formateando particion USER (FAT32 BIS)...");

		u32 user_sectors = resized_count - user_offset - 33u;
		user_sectors = ALIGN_DOWN(user_sectors, 0x20u); /* 16 KiB cluster alignment */
		disk_set_info(DRIVE_EMU, SET_SECTOR_COUNT, &user_sectors);

		emmc_part_t user_part;
		memset(&user_part, 0, sizeof(user_part));
		user_part.lba_start = user_offset;
		user_part.lba_end   = user_offset + user_sectors - 1u;
		strcpy(user_part.name, "USER");

		nx_emmc_bis_init(&user_part, true, gpp_sd_lba);

		u8 *work = (u8 *)malloc(SZ_4M);
		if (!work)
		{
			nx_emmc_bis_end();
			_set_err(out_res->err_msg, sizeof(out_res->err_msg), "Sin memoria para formatear USER");
			goto cleanup;
		}

		FRESULT mkfs_err = f_mkfs("emu:", FM_FAT32 | FM_SFD | FM_PRF2, 16384, work, SZ_4M);
		free(work);

		/* Flush BIS cache to SD and wipe BIS AES keyslots immediately. */
		nx_emmc_bis_end();
		_bis_keys_clear();
		bis_loaded = false;

		if (mkfs_err != FR_OK)
		{
			s_printf(out_res->err_msg, "Error formateando USER FAT32 (err %d)", (int)mkfs_err);
			goto cleanup;
		}

		_emit_progress(cb, cb_ctx, EMUMMC_STEP_WRITE_GPT, 97u, done_sct, grand_total,
		               t0_ms, true, "Actualizando tablas GPT y MBR de emuMMC...");

		mbr_t *emu_mbr = (mbr_t *)malloc(sizeof(mbr_t));
		gpt_t *gpt = (gpt_t *)zalloc(sizeof(gpt_t));
		gpt_header_t *gpt_hdr_backup = (gpt_header_t *)zalloc(sizeof(gpt_header_t));
		u8 *zero_sec = (u8 *)zalloc(EMMC_BLOCKSIZE);

		if (!emu_mbr || !gpt || !gpt_hdr_backup || !zero_sec)
		{
			if (emu_mbr) free(emu_mbr);
			if (gpt) free(gpt);
			if (gpt_hdr_backup) free(gpt_hdr_backup);
			if (zero_sec) free(zero_sec);
			_set_err(out_res->err_msg, sizeof(out_res->err_msg), "Sin memoria para escribir GPT");
			goto cleanup;
		}

		emmc_set_partition(EMMC_GPP);
		bool gpt_io_ok = _emmc_read_retry(0, 1, emu_mbr) &&
		                 _emmc_read_retry(1, sizeof(gpt_t) >> 9, gpt);
		if (!gpt_io_ok)
		{
			free(emu_mbr);
			free(gpt);
			free(gpt_hdr_backup);
			free(zero_sec);
			_set_err(out_res->err_msg, sizeof(out_res->err_msg), "Error leyendo GPT de eMMC");
			goto cleanup;
		}

		static const u8 user_utf16[8] = { 'U', 0, 'S', 0, 'E', 0, 'R', 0 };
		u32 gpt_entry_idx = 0;
		for (gpt_entry_idx = 0; gpt_entry_idx < gpt->header.num_part_ents && gpt_entry_idx < 128u; gpt_entry_idx++)
		{
			if (memcmp(gpt->entries[gpt_entry_idx].name, user_utf16, 8) == 0)
				break;
		}

		if (gpt_entry_idx >= gpt->header.num_part_ents || gpt_entry_idx >= 128u)
		{
			free(emu_mbr);
			free(gpt);
			free(gpt_hdr_backup);
			free(zero_sec);
			_set_err(out_res->err_msg, sizeof(out_res->err_msg), "Particion USER no encontrada en GPT");
			goto cleanup;
		}

		/* Exact Hekate GPT/MBR resize fields & CRC32 updates. */
		emu_mbr->partitions[0].size_sct     = resized_count - 1u;
		gpt->entries[gpt_entry_idx].lba_end = user_part.lba_end;

		gpt->header.alt_lba         = resized_count - 1u;
		gpt->header.last_use_lba    = resized_count - 34u;
		gpt->header.part_ents_crc32 = crc32_calc(0, (const u8 *)gpt->entries,
		                                         sizeof(gpt_entry_t) * gpt->header.num_part_ents);
		gpt->header.crc32           = 0;
		gpt->header.crc32           = crc32_calc(0, (const u8 *)&gpt->header, gpt->header.size);

		memcpy(gpt_hdr_backup, &gpt->header, sizeof(gpt_header_t));
		gpt_hdr_backup->my_lba       = resized_count - 1u;
		gpt_hdr_backup->alt_lba      = 1u;
		gpt_hdr_backup->part_ent_lba = resized_count - 33u;
		gpt_hdr_backup->crc32        = 0;
		gpt_hdr_backup->crc32        = crc32_calc(0, (const u8 *)gpt_hdr_backup, gpt_hdr_backup->size);

		bool write_ok =
			_sd_write_retry(gpp_sd_lba + (u32)gpt->header.my_lba, sizeof(gpt_t) >> 9, gpt) &&
			_sd_write_retry(gpp_sd_lba + (u32)gpt_hdr_backup->part_ent_lba, (sizeof(gpt_entry_t) * 128u) >> 9, gpt->entries) &&
			_sd_write_retry(gpp_sd_lba + (u32)gpt_hdr_backup->my_lba, 1, gpt_hdr_backup) &&
			_sd_write_retry(gpp_sd_lba, 1, emu_mbr) &&
			_sd_write_retry(sector_start + NAND_PATROL_SECTOR, 1, zero_sec);

		free(emu_mbr);
		free(gpt);
		free(gpt_hdr_backup);
		free(zero_sec);

		if (!write_ok)
		{
			_set_err(out_res->err_msg, sizeof(out_res->err_msg), "Error escribiendo GPT/MBR de emuMMC");
			goto cleanup;
		}
	}

	/* Step 6: Commit SD MBR partition entry (0xE0) only after all raw writes succeeded. */
	if (!_update_sd_mbr_entry(cand, out_res->err_msg, sizeof(out_res->err_msg)))
		goto cleanup;

	/* Step 7: Close eMMC, remount SD, save raw_based & emummc.ini (enabled=ON). */
	emmc_end();
	emmc_open = false;

	_emit_progress(cb, cb_ctx, EMUMMC_STEP_SAVE_CFG, 99u, done_sct, grand_total,
	               t0_ms, is_resized, "Guardando raw_based y activando emuMMC...");

	if (sd_mount() != 0)
	{
		_set_err(out_res->err_msg, sizeof(out_res->err_msg), "Error al remontar microSD");
		goto cleanup;
	}
	sd_was_unmounted = false;

	if (!emummc_cfg_save_raw(cand->mbr_idx, sector_start, out_res->path))
	{
		_set_err(out_res->err_msg, sizeof(out_res->err_msg), "Error guardando emuMMC/emummc.ini");
		goto cleanup;
	}

	out_res->elapsed_s = (get_tmr_ms() - t0_ms) / 1000u;
	out_res->ok        = true;

	_emit_progress(cb, cb_ctx, EMUMMC_STEP_DONE, 100u, grand_total, grand_total,
	               t0_ms, is_resized, "emuMMC creada y habilitada!");
	return true;

cleanup:
	if (bis_loaded)
		_bis_keys_clear();
	if (emmc_open)
		emmc_end();
	if (sd_was_unmounted)
		sd_mount();
	out_res->elapsed_s = (get_tmr_ms() - t0_ms) / 1000u;
	return false;
}
