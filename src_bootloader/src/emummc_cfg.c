/*
 * StratosNX-CFW Bootloader - emuMMC/emummc.ini reader & safe toggle writer
 */
#include <string.h>
#include <stdlib.h>

#include <mem/heap.h>
#include <storage/sd.h>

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

bool emummc_cfg_load(stratos_emummc_state_t *st)
{
	memset(st, 0, sizeof(*st));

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

	bool has_section = false;
	bool has_path_or_sector = false;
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

		if (!strncmp(trim, "[emummc]", 8))
		{
			has_section = true;
		}
		else if (_starts_with_key(trim, "enabled"))
		{
			const char *val = _value_after_eq(trim);
			st->enabled = (val[0] == '1');
		}
		else if (_starts_with_key(trim, "path"))
		{
			const char *val = _value_after_eq(trim);
			u32 len = 0;
			while (val[len] && val[len] != '\r' && val[len] != '\n' && len < sizeof(st->path) - 1)
			{
				st->path[len] = val[len];
				len++;
			}
			while (len > 0 && (st->path[len - 1] == ' ' || st->path[len - 1] == '\t'))
				len--;
			st->path[len] = '\0';
			if (len > 0)
				has_path_or_sector = true;
		}
		else if (_starts_with_key(trim, "sector"))
		{
			has_path_or_sector = true;
		}

		if (!saved)
			break;
		p++;
		if (saved == '\r' && *p == '\n')
			p++;
	}

	free(text);
	st->exists = has_section || has_path_or_sector;
	return st->exists;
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

		/* Temporarily NUL-terminate line copy for matching */
		char tmp_line[256];
		u32 copy_len = line_len < sizeof(tmp_line) - 1 ? line_len : sizeof(tmp_line) - 1;
		memcpy(tmp_line, line, copy_len);
		tmp_line[copy_len] = '\0';

		if (_starts_with_key(tmp_line, "enabled"))
		{
			const char *new_kv = enable ? "enabled=1" : "enabled=0";
			memcpy(out + out_pos, new_kv, 9);
			out_pos += 9;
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

		/* If [emummc] header was just written and there's no enabled= anywhere yet,
		   we check at the end if we need to insert it; simple fallback handles it cleanly. */
	}

	if (!replaced)
	{
		if (out_pos > 0 && out[out_pos - 1] != '\n')
			out[out_pos++] = '\n';
		const char *new_kv = enable ? "enabled=1\n" : "enabled=0\n";
		memcpy(out + out_pos, new_kv, 10);
		out_pos += 10;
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
