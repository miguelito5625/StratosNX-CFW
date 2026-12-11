/*
 * StratosNX-CFW Bootloader - Temporary microSD Dock HDMI Debug Logger
 */
#include "dock_log.h"

#if DOCK_DEBUG_LOG_ENABLE

#include <stdarg.h>
#include <string.h>

#include <libs/fatfs/ff.h>
#include <soc/timer.h>
#include <storage/sd.h>

#define DOCK_LOG_DIR       "StratosNX"
#define DOCK_LOG_PATH      "StratosNX/dock_debug.log"
#define DOCK_LOG_MAX_LINES 1500u

static bool s_log_ready = false;
static u32  s_log_lines = 0;

static void _buf_putc(char *out, u32 max, u32 *pos, char c)
{
	if (*pos + 1u < max)
		out[(*pos)++] = c;
}

static void _buf_puts(char *out, u32 max, u32 *pos, const char *s)
{
	if (!s)
		s = "(null)";
	while (*s)
		_buf_putc(out, max, pos, *s++);
}

static void _buf_put_uint(char *out, u32 max, u32 *pos, u32 val, u32 base,
                          bool upper, int width, char pad)
{
	char tmp[16];
	int n = 0;
	const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";

	if (val == 0u)
	{
		tmp[n++] = '0';
	}
	else
	{
		while (val && n < (int)sizeof(tmp))
		{
			tmp[n++] = digits[val % base];
			val /= base;
		}
	}

	while (n < width)
	{
		_buf_putc(out, max, pos, pad);
		width--;
	}
	while (n > 0)
		_buf_putc(out, max, pos, tmp[--n]);
}

static u32 _mini_vsnprintf(char *out, u32 max, const char *fmt, va_list ap)
{
	u32 pos = 0;
	if (!out || max == 0)
		return 0;

	while (*fmt && pos + 1u < max)
	{
		if (*fmt != '%')
		{
			_buf_putc(out, max, &pos, *fmt++);
			continue;
		}
		fmt++;
		if (*fmt == '%')
		{
			_buf_putc(out, max, &pos, *fmt++);
			continue;
		}

		char pad = ' ';
		if (*fmt == '0')
		{
			pad = '0';
			fmt++;
		}

		int width = 0;
		while (*fmt >= '0' && *fmt <= '9')
		{
			width = width * 10 + (*fmt - '0');
			fmt++;
		}

		/* Skip optional length modifiers ('l', 'u' before 'x' etc.) */
		while (*fmt == 'l')
			fmt++;

		switch (*fmt)
		{
		case 's':
			_buf_puts(out, max, &pos, va_arg(ap, const char *));
			break;
		case 'c':
			_buf_putc(out, max, &pos, (char)va_arg(ap, int));
			break;
		case 'd':
		case 'i':
		{
			s32 v = va_arg(ap, s32);
			u32 uv;
			if (v < 0)
			{
				_buf_putc(out, max, &pos, '-');
				uv = (u32)(-(v + 1)) + 1u;
				if (width > 0)
					width--;
			}
			else
			{
				uv = (u32)v;
			}
			_buf_put_uint(out, max, &pos, uv, 10u, false, width, pad);
			break;
		}
		case 'u':
			_buf_put_uint(out, max, &pos, va_arg(ap, u32), 10u, false, width, pad);
			break;
		case 'x':
			_buf_put_uint(out, max, &pos, va_arg(ap, u32), 16u, false, width, pad);
			break;
		case 'X':
			_buf_put_uint(out, max, &pos, va_arg(ap, u32), 16u, true, width, pad);
			break;
		default:
			_buf_putc(out, max, &pos, '%');
			if (*fmt)
				_buf_putc(out, max, &pos, *fmt);
			break;
		}

		if (*fmt)
			fmt++;
	}

	out[pos] = '\0';
	return pos;
}

static void _write_line_to_sd(const char *line, u32 len)
{
	if (!s_log_ready || !sd_get_card_mounted() || s_log_lines >= DOCK_LOG_MAX_LINES)
		return;

	FIL fp;
	if (f_open(&fp, DOCK_LOG_PATH, FA_OPEN_APPEND | FA_WRITE) != FR_OK)
		return;

	UINT bw = 0;
	(void)f_write(&fp, line, len, &bw);
	(void)f_sync(&fp);
	(void)f_close(&fp);
	s_log_lines++;
}

void dock_log_init(bool sd_ok)
{
	s_log_ready = false;
	s_log_lines = 0;

	if (!sd_ok || !sd_get_card_mounted())
		return;

	FRESULT dr = f_mkdir(DOCK_LOG_DIR);
	if (dr != FR_OK && dr != FR_EXIST)
		return;

	FIL fp;
	if (f_open(&fp, DOCK_LOG_PATH, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
		return;

	static const char hdr[] = "=== StratosNX-CFW Bootloader Dock HDMI Debug Log ===\r\n";
	UINT bw = 0;
	(void)f_write(&fp, hdr, sizeof(hdr) - 1u, &bw);
	(void)f_sync(&fp);
	(void)f_close(&fp);

	s_log_ready = true;
}

void dock_log_printf(const char *fmt, ...)
{
	if (!s_log_ready || !fmt || s_log_lines >= DOCK_LOG_MAX_LINES)
		return;

	char buf[256];
	u32 pos = 0;

	_buf_putc(buf, sizeof(buf), &pos, '[');
	_buf_put_uint(buf, sizeof(buf), &pos, get_tmr_ms(), 10u, false, 6, '0');
	_buf_puts(buf, sizeof(buf), &pos, " ms] ");

	va_list ap;
	va_start(ap, fmt);
	u32 msg_len = _mini_vsnprintf(buf + pos, sizeof(buf) - pos - 2u, fmt, ap);
	va_end(ap);
	pos += msg_len;

	if (pos + 2u < sizeof(buf))
	{
		buf[pos++] = '\r';
		buf[pos++] = '\n';
		buf[pos]   = '\0';
	}

	_write_line_to_sd(buf, pos);
}

void dock_log_hex(const char *prefix, const u8 *buf, u32 len)
{
	if (!s_log_ready || !buf || len == 0 || s_log_lines >= DOCK_LOG_MAX_LINES)
		return;

	char out[256];
	u32 pos = 0;

	_buf_putc(out, sizeof(out), &pos, '[');
	_buf_put_uint(out, sizeof(out), &pos, get_tmr_ms(), 10u, false, 6, '0');
	_buf_puts(out, sizeof(out), &pos, " ms] ");
	if (prefix)
	{
		_buf_puts(out, sizeof(out), &pos, prefix);
		_buf_putc(out, sizeof(out), &pos, ' ');
	}

	for (u32 i = 0; i < len && (pos + 5u) < sizeof(out); i++)
	{
		if (i > 0)
			_buf_putc(out, sizeof(out), &pos, ' ');
		_buf_put_uint(out, sizeof(out), &pos, buf[i], 16u, true, 2, '0');
	}

	if (pos + 2u < sizeof(out))
	{
		out[pos++] = '\r';
		out[pos++] = '\n';
		out[pos]   = '\0';
	}

	_write_line_to_sd(out, pos);
}

void dock_log_end(void)
{
	if (s_log_ready)
	{
		dock_log_printf("LOG: closing before payload handoff / poweroff");
		s_log_ready = false;
	}
}

#endif /* DOCK_DEBUG_LOG_ENABLE */
