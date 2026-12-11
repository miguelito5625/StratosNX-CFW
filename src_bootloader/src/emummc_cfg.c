/*
 * StratosNX-CFW Bootloader - emuMMC/emummc.ini reader, verifier & safe writer
 */
#include <string.h>
#include <stdlib.h>

#include <libs/fatfs/ff.h>
#include <mem/heap.h>
#include <storage/sd.h>
#include <utils/sprintf.h>
#include <utils/util.h>

#include "emummc_cfg.h"

#define EMUMMC_INI_PATH "emuMMC/emummc.ini"

static bool _starts_with_key(const char *line, const char *key)
{
	while (*line == ' ' || *line == '\t')
		line++;

	u32 klen = strlen(key);
	if (strncmp(line, key, klen) != 0)
		return false;

	line += klen;
	while (*line == ' ' || *line == '\t')
		line++;

	return (*line == '=');
}

static const char *_value_after_eq(const char *line)
{
	while (*line && *line != '=')
		line++;
	if (*line == '=')
		line++;
	while (*line == ' ' || *line == '\t')
		line++;
	return line;
}

static bool _verify_raw_emummc_sector(u32 sector_start)
{
	if (sector_start == 0)
		return false;

	/* GPP GPT header lives at sector_start + 0x4000 (BOOT0+BOOT1) + 1 (LBA 1). */
	u32 gpt_lba = sector_start + 0x4001u;
	if (gpt_lba <= sector_start || gpt_lba >= sd_storage.sec_cnt)
		return false;

	u8 *sec = (u8 *)malloc(SD_BLOCKSIZE);
	if (!sec)
		return false;

	bool ok = false;
	if (sdmmc_storage_read(&sd_storage, gpt_lba, 1, sec) == 0)
		ok = (memcmp(sec, "EFI PART", 8) == 0);

	free(sec);
	return ok;
}

static bool _verify_file_emummc_path(const char *base_path)
{
	if (!base_path || !base_path[0])
		return false;

	char probe[144];
	u32 plen = strlen(base_path);
	if (plen + 16 >= sizeof(probe))
		return false;

	s_printf(probe, "%s/file_based", base_path);
	if (f_stat(probe, NULL) == FR_OK)
		return true;

	s_printf(probe, "%s/eMMC/BOOT0", base_path);
	if (f_stat(probe, NULL) == FR_OK)
		return true;

	return false;
}

bool emummc_cfg_load(stratos_emummc_state_t *st)
{
	memset(st, 0, sizeof(*st));

	if (!sd_get_card_mounted())
		return false;

	u32 size = 0;
	char *buf = (char *)sd_file_read(EMUMMC_INI_PATH, &size);
	if (!buf || size == 0)
	{
		if (buf)
			free(buf);
		return false;
	}

	char *text = (char *)malloc(size + 1);
	if (!text)
	{
		free(buf);
		return false;
	}
	memcpy(text, buf, size);
	text[size] = '\0';
	free(buf);

	bool in_emummc = false;
	bool saw_section = false;
	bool parsed_enabled = false;
	u8   parsed_en_val  = 0;
	u32  parsed_sector  = 0;
	char parsed_path[96];
	parsed_path[0] = '\0';

	char *p = text;
	while (*p)
	{
		char *line = p;
		while (*p && *p != '\n' && *p != '\r')
			p++;
		char saved = *p;
		*p = '\0';

		const char *trim = line;
		while (*trim == ' ' || *trim == '\t')
			trim++;

		if (trim[0] == '[')
		{
			in_emummc = (strncmp(trim, "[emummc]", 8) == 0);
			if (in_emummc)
				saw_section = true;
		}
		else if (in_emummc || !saw_section)
		{
			if (_starts_with_key(trim, "enabled"))
			{
				const char *val = _value_after_eq(trim);
				int v = atoi(val);
				parsed_enabled = (val[0] != '\0' && val[0] != '0');
				parsed_en_val  = (v >= 1 && v <= 3) ? (u8)v : (parsed_enabled ? 1u : 0u);
			}
			else if (_starts_with_key(trim, "sector"))
			{
				const char *val = _value_after_eq(trim);
				parsed_sector = (u32)strtol(val, NULL, 16);
			}
			else if (_starts_with_key(trim, "path"))
			{
				const char *val = _value_after_eq(trim);
				u32 len = 0;
				while (val[len] && val[len] != '\r' && val[len] != '\n' && len < sizeof(parsed_path) - 1)
				{
					parsed_path[len] = val[len];
					len++;
				}
				while (len > 0 && (parsed_path[len - 1] == ' ' || parsed_path[len - 1] == '\t'))
					len--;
				parsed_path[len] = '\0';
			}
		}

		if (!saved)
			break;
		p++;
		if (saved == '\r' && *p == '\n')
			p++;
	}

	free(text);

	/* Verify the configured emuMMC actually exists on the microSD card. */
	bool valid = false;
	if (parsed_sector != 0)
		valid = _verify_raw_emummc_sector(parsed_sector);
	else if (parsed_path[0] != '\0')
		valid = _verify_file_emummc_path(parsed_path);

	if (!valid)
	{
		st->exists      = false;
		st->enabled     = false;
		st->enabled_val = 0;
		st->sector      = 0;
		st->path[0]     = '\0';
		return false;
	}

	st->exists      = true;
	st->enabled     = parsed_enabled;
	st->enabled_val = parsed_en_val ? parsed_en_val : 1u;
	st->sector      = parsed_sector;
	strncpy(st->path, parsed_path, sizeof(st->path) - 1);
	st->path[sizeof(st->path) - 1] = '\0';
	return true;
}

bool emummc_cfg_set_enabled(stratos_emummc_state_t *st, bool enable)
{
	if (!st || !st->exists)
		return false;

	u32 size = 0;
	char *buf = (char *)sd_file_read(EMUMMC_INI_PATH, &size);
	if (!buf || size == 0 || size > 4096)
	{
		if (buf)
			free(buf);
		return false;
	}

	char *in = (char *)malloc(size + 1);
	char *out = (char *)malloc(size + 64);
	if (!in || !out)
	{
		free(buf);
		if (in) free(in);
		if (out) free(out);
		return false;
	}

	memcpy(in, buf, size);
	in[size] = '\0';
	free(buf);

	u8 en_digit = (st->enabled_val >= 1 && st->enabled_val <= 3) ? st->enabled_val : 1u;
	char kv_on[12];
	s_printf(kv_on, "enabled=%d", (int)en_digit);

	u32 out_pos = 0;
	bool replaced = false;
	char *p = in;

	while (*p)
	{
		char *line = p;
		while (*p && *p != '\n' && *p != '\r')
			p++;

		u32 line_len = (u32)(p - line);
		bool has_cr = false;
		bool has_lf = false;
		if (*p == '\r')
		{
			has_cr = true;
			p++;
			if (*p == '\n')
			{
				has_lf = true;
				p++;
			}
		}
		else if (*p == '\n')
		{
			has_lf = true;
			p++;
		}

		char tmp_line[256];
		u32 copy_len = line_len < sizeof(tmp_line) - 1 ? line_len : sizeof(tmp_line) - 1;
		memcpy(tmp_line, line, copy_len);
		tmp_line[copy_len] = '\0';

		if (_starts_with_key(tmp_line, "enabled"))
		{
			const char *new_kv = enable ? kv_on : "enabled=0";
			u32 kv_len = strlen(new_kv);
			memcpy(out + out_pos, new_kv, kv_len);
			out_pos += kv_len;
			replaced = true;
		}
		else
		{
			memcpy(out + out_pos, line, line_len);
			out_pos += line_len;
		}

		if (has_cr)
			out[out_pos++] = '\r';
		if (has_lf)
			out[out_pos++] = '\n';
	}

	if (!replaced)
	{
		if (out_pos > 0 && out[out_pos - 1] != '\n')
			out[out_pos++] = '\n';
		const char *new_kv = enable ? kv_on : "enabled=0";
		u32 kv_len = strlen(new_kv);
		memcpy(out + out_pos, new_kv, kv_len);
		out_pos += kv_len;
		out[out_pos++] = '\n';
	}

	int res = sd_save_to_file(out, out_pos, EMUMMC_INI_PATH);

	free(in);
	free(out);

	if (res == 0)
	{
		st->enabled = enable;
		return true;
	}
	return false;
}

bool emummc_cfg_save_raw(u32 part_idx, u32 sector_start, const char *path)
{
	if (!part_idx || !sector_start || !path || !path[0])
		return false;

	if (sd_mount() != 0)
		return false;

	f_mkdir("emuMMC");
	f_mkdir(path);

	/* Write 4-byte little-endian sector_start into <path>/raw_based (Hekate standard). */
	char raw_based_path[128];
	s_printf(raw_based_path, "%s/raw_based", path);

	FIL fp;
	if (f_open(&fp, raw_based_path, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
		return false;

	UINT bw = 0;
	FRESULT fr = f_write(&fp, &sector_start, sizeof(sector_start), &bw);
	f_close(&fp);
	if (fr != FR_OK || bw != sizeof(sector_start))
		return false;

	/* Compute Hekate ID from last 4 characters of path (e.g. "RAW1" -> 0x31574152). */
	u32 id_from_path = 0;
	u32 plen = strlen(path);
	if (plen >= 4)
		memcpy(&id_from_path, path + plen - 4, 4);

	char ini_buf[320];
	s_printf(ini_buf,
	         "[emummc]\n"
	         "enabled=%d\n"
	         "sector=0x%x\n"
	         "path=%s\n"
	         "id=0x%x\n"
	         "nintendo_path=%s/Nintendo\n",
	         (int)part_idx, sector_start, path, id_from_path, path);

	return (sd_save_to_file(ini_buf, strlen(ini_buf), EMUMMC_INI_PATH) == 0);
}
