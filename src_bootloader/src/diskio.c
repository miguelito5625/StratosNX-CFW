/*-----------------------------------------------------------------------*/
/* Low level disk I/O module for StratosNX Bootloader (SD + BIS emuMMC)  */
/* Based on FatFs (C) ChaN, 2016 and Hekate Nyx (C) CTCaer, 2018-2025    */
/*-----------------------------------------------------------------------*/

#include <string.h>

#include <bdk.h>
#include <storage/nx_emmc_bis.h>

#include <libs/fatfs/diskio.h> /* FatFs lower layer API */

static u32 sd_rsvd_sectors = 0;
static u32 emummc_sectors  = 0;

DSTATUS disk_status(BYTE pdrv)
{
	(void)pdrv;
	return 0;
}

DSTATUS disk_initialize(BYTE pdrv)
{
	(void)pdrv;
	return 0;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, DWORD sector, UINT count)
{
	switch (pdrv)
	{
	case DRIVE_SD:
		return sdmmc_storage_read(&sd_storage, sector, count, (void *)buff);
	case DRIVE_EMMC:
		return sdmmc_storage_read(&emmc_storage, sector, count, (void *)buff);
	case DRIVE_BIS:
	case DRIVE_EMU:
		return nx_emmc_bis_read(sector, count, (void *)buff);
	default:
		return RES_ERROR;
	}
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, DWORD sector, UINT count)
{
	switch (pdrv)
	{
	case DRIVE_SD:
		return sdmmc_storage_write(&sd_storage, sector, count, (void *)buff);
	case DRIVE_EMMC:
	case DRIVE_BIS:
		return RES_WRPRT;
	case DRIVE_EMU:
		return nx_emmc_bis_write(sector, count, (void *)buff);
	default:
		return RES_ERROR;
	}
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
	DWORD *buf = (DWORD *)buff;

	switch (pdrv)
	{
	case DRIVE_SD:
		switch (cmd)
		{
		case GET_SECTOR_COUNT:
			*buf = sd_storage.sec_cnt - sd_rsvd_sectors;
			break;
		case GET_BLOCK_SIZE:
			*buf = 32768; /* Align to 16MB. */
			break;
		default:
			break;
		}
		break;

	case DRIVE_EMU:
		switch (cmd)
		{
		case GET_SECTOR_COUNT:
			*buf = emummc_sectors;
			break;
		case GET_BLOCK_SIZE:
			*buf = 16384; /* Align to 8MB (with BOOT0/1 data aligns to 16MB BU). */
			break;
		default:
			break;
		}
		break;

	default:
		switch (cmd)
		{
		case CTRL_SYNC:
			break;
		case GET_SECTOR_COUNT:
		case GET_BLOCK_SIZE:
			*buf = 0;
			break;
		default:
			break;
		}
		break;
	}

	return RES_OK;
}

DRESULT disk_set_info(BYTE pdrv, BYTE cmd, void *buff)
{
	DWORD *buf = (DWORD *)buff;

	if (cmd == SET_SECTOR_COUNT)
	{
		switch (pdrv)
		{
		case DRIVE_SD:
			sd_rsvd_sectors = *buf;
			break;
		case DRIVE_EMU:
			emummc_sectors = *buf;
			break;
		default:
			break;
		}
	}

	return RES_OK;
}
