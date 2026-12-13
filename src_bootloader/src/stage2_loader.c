/*
 * StratosNX-CFW Bootloader - Stage 1 -> Stage 2 DRAM Loader
 *
 * Safely loads StratosNX/bootmenu.bin from microSD into DRAM (0x81000000),
 * verifies magic/ABI/address bounds/CRC32, cleanly tears down SDMMC1,
 * flushes/invalidates the BPMP MMU cache, and branches to Stage 2.
 * Any error returns false so Stage 1 seamlessly runs its built-in fallback UI.
 *
 * License: GNU GPLv2
 */
#include <string.h>
#include <stdlib.h>

#include <mem/heap.h>
#include <soc/bpmp.h>
#include <soc/fuse.h>
#include <soc/hw_init.h>
#include <storage/sd.h>
#include <utils/btn.h>
#include <utils/types.h>

#include "dock_log.h"
#include "stage2_abi.h"
#include "stage2_loader.h"

extern void irq_disable_cpu_irq_exceptions(void);

typedef void (*stage2_entry_fn_t)(const stratos_stage1_handoff_t *handoff);

static u32 _crc32_calc(const u8 *data, u32 len)
{
	u32 crc = 0xFFFFFFFFu;
	for (u32 i = 0; i < len; i++)
	{
		crc ^= data[i];
		for (u32 b = 0; b < 8u; b++)
			crc = (crc >> 1) ^ (0xEDB88320u & (u32)(-(s32)(crc & 1u)));
	}
	return ~crc;
}

bool stage2_try_launch(bool sd_ok, bool is_mariko, u32 stage1_version)
{
	if (!sd_ok)
		return false;

	/* Safe Mode recovery shortcut: holding VOL+ skips Stage 2 and runs Stage 1 UI. */
	if (btn_read_vol() == BTN_VOL_UP)
	{
		dock_log_printf("STAGE1: VOL+ held -> Safe Mode (Stage 1 fallback)");
		return false;
	}

	u32 file_sz = 0;
	u8 *buf = (u8 *)sd_file_read(STAGE2_FILE_PATH, &file_sz);
	if (!buf || file_sz < (sizeof(stratos_stage2_hdr_t) + 64u))
	{
		if (buf)
			free(buf);
		dock_log_printf("STAGE1: %s not found -> fallback to Stage 1 UI", STAGE2_FILE_PATH);
		return false;
	}

	if (file_sz > STAGE2_MAX_IMAGE_SIZE)
	{
		free(buf);
		dock_log_printf("STAGE1: Stage 2 too large (%u B) -> fallback", file_sz);
		return false;
	}

	const stratos_stage2_hdr_t *hdr = (const stratos_stage2_hdr_t *)buf;
	if (hdr->magic != STAGE2_MAGIC ||
	    hdr->version != STAGE2_ABI_VERSION ||
	    hdr->load_addr != STAGE2_LOAD_ADDR ||
	    hdr->entry_addr != STAGE2_ENTRY_ADDR ||
	    hdr->image_size != file_sz ||
	    hdr->bss_end <= STAGE2_ENTRY_ADDR ||
	    hdr->bss_end >= STAGE2_MAX_END_ADDR)
	{
		dock_log_printf("STAGE1: Stage 2 header invalid (magic=0x%08X ver=%u sz=%u bss=0x%08X)",
		                hdr->magic, hdr->version, hdr->image_size, hdr->bss_end);
		free(buf);
		return false;
	}

	u32 calc_crc = _crc32_calc(buf + sizeof(stratos_stage2_hdr_t),
	                           file_sz - sizeof(stratos_stage2_hdr_t));
	if (calc_crc != hdr->payload_crc32)
	{
		dock_log_printf("STAGE1: Stage 2 CRC32 mismatch (calc=0x%08X exp=0x%08X)",
		                calc_crc, hdr->payload_crc32);
		free(buf);
		return false;
	}

	/* Stage image at verified DRAM load address (0x81000000). */
	memcpy((void *)STAGE2_LOAD_ADDR, buf, file_sz);
	u32 entry_addr = hdr->entry_addr;
	free(buf);

	/* Populate Stage 1 -> Stage 2 handoff block at 0x81FFF800. */
	stratos_stage1_handoff_t *handoff = (stratos_stage1_handoff_t *)STAGE2_HANDOFF_ADDR;
	memset(handoff, 0, sizeof(*handoff));
	handoff->magic          = STAGE1_HANDOFF_MAGIC;
	handoff->version        = STAGE1_HANDOFF_VERSION;
	handoff->chip_id        = hw_get_chip_id();
	handoff->hw_type        = fuse_read_hw_type();
	handoff->is_mariko      = is_mariko ? 1u : 0u;
	handoff->stage1_version = stage1_version;
	handoff->crc32          = _crc32_calc((const u8 *)handoff,
	                                      sizeof(*handoff) - sizeof(handoff->crc32));

	dock_log_printf("STAGE1: Launching Stage 2 at 0x%08X (%u B, CRC 0x%08X)",
	                entry_addr, file_sz, calc_crc);
	dock_log_end();

	/* Clean SDMMC1 teardown so Stage 2 initializes its own FatFS/SDMMC state cleanly. */
	sd_end();

	/* Disable IRQs and clean+invalidate BPMP cache before executing newly copied DRAM code. */
	irq_disable_cpu_irq_exceptions();
	bpmp_mmu_maintenance(BPMP_MMU_MAINT_CLN_INV_WAY, false);

	stage2_entry_fn_t jump = (stage2_entry_fn_t)entry_addr;
	jump(handoff);

	return true; /* Unreachable */
}
