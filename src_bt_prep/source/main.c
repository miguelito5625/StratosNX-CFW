/*
 * StratosBTPrep - StratosNX Boot Menu Bluetooth Preparation & Firmware Extractor
 *
 * Runs once inside Horizon OS (Atmosphere) to prepare all data needed by the
 * StratosNX Stage 2 bare-metal Bluetooth bootloader:
 *  1. Safely backs up and enables atmosphere!enable_external_bluetooth_db = u8!0x1
 *  2. Reads console BD_ADDR via set:cal (fallback: btdrv adapter property)
 *  3. Reads paired controllers via set:sys and verifies/exports
 *     sdmc:/atmosphere/bluetooth_devices.db (exact Atmosphere binary format)
 *  4. Extracts Broadcom BCM4356 PatchRAM (.hcd) from the console's own
 *     bluetooth sysmodule (010000000000000B) to sdmc:/StratosNX/bt/bcm4356.hcd
 *  5. Writes verified metadata to sdmc:/StratosNX/bt/host_info.bin
 *
 * License: GNU GPLv2
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>

#include <switch.h>

#include "bt_host_info_fmt.h"

#define BT_SYSMODULE_TID      0x010000000000000BULL
#define BT_DB_MAX_ENTRIES     64
#define BT_DB_PATH            "sdmc:/atmosphere/bluetooth_devices.db"
#define SYS_SETTINGS_PATH     "sdmc:/atmosphere/config/system_settings.ini"
#define SYS_SETTINGS_BAK_PATH "sdmc:/atmosphere/config/system_settings.ini.bak"
#define STRATOS_BT_DIR        "sdmc:/StratosNX/bt"
#define HOST_INFO_PATH        "sdmc:/StratosNX/bt/host_info.bin"
#define HCD_OUTPUT_PATH       "sdmc:/StratosNX/bt/bcm4356.hcd"

#define NINTENDO_VID          0x057Eu
#define PID_JOYCON_L          0x2006u
#define PID_JOYCON_R          0x2007u
#define PID_PRO_CONTROLLER    0x2009u
#define PID_JOYCON_GRIP       0x200Eu
#define PID_SNES_CONTROLLER   0x2017u
#define PID_N64_CONTROLLER    0x2019u

/* NSO0 executable header (Horizon OS) */
typedef struct __attribute__((packed))
{
	uint32_t file_offset;
	uint32_t memory_offset;
	uint32_t size;
} nso_segment_t;

typedef struct __attribute__((packed))
{
	uint32_t      magic; /* "NSO0" = 0x304F534E */
	uint32_t      version;
	uint32_t      reserved0;
	uint32_t      flags; /* bit0=text_comp, bit1=ro_comp, bit2=data_comp */
	nso_segment_t text;
	uint32_t      module_name_offset;
	nso_segment_t ro;
	uint32_t      module_name_size;
	nso_segment_t data;
	uint32_t      bss_size;
	uint8_t       module_id[0x20];
	uint32_t      text_file_size;
	uint32_t      ro_file_size;
	uint32_t      data_file_size;
	uint8_t       reserved1[0x1C];
} nso_header_t;

static uint32_t crc32_calc(const void *data, size_t len)
{
	const uint8_t *p = (const uint8_t *)data;
	uint32_t crc = 0xFFFFFFFFu;
	for (size_t i = 0; i < len; i++)
	{
		crc ^= p[i];
		for (int b = 0; b < 8; b++)
			crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
	}
	return ~crc;
}

static void mkdir_p(const char *path)
{
	char tmp[256];
	snprintf(tmp, sizeof(tmp), "%s", path);
	for (char *p = tmp + 6; *p; p++)
	{
		if (*p == '/')
		{
			*p = '\0';
			mkdir(tmp, 0777);
			*p = '/';
		}
	}
	mkdir(tmp, 0777);
}

/* Minimal, safe LZ4 raw block decompressor for NSO0 segments */
static bool lz4_decompress_block(const uint8_t *src, size_t src_sz, uint8_t *dst, size_t dst_sz)
{
	size_t sp = 0;
	size_t dp = 0;

	while (sp < src_sz)
	{
		uint8_t token = src[sp++];
		size_t lit_len = (token >> 4) & 0x0Fu;
		if (lit_len == 15u)
		{
			uint8_t add;
			do {
				if (sp >= src_sz) return false;
				add = src[sp++];
				lit_len += add;
			} while (add == 255u);
		}

		if (sp + lit_len > src_sz || dp + lit_len > dst_sz)
			return false;
		if (lit_len)
		{
			memcpy(dst + dp, src + sp, lit_len);
			sp += lit_len;
			dp += lit_len;
		}

		if (sp >= src_sz)
			break;

		if (sp + 2u > src_sz)
			return false;
		uint16_t offset = (uint16_t)src[sp] | ((uint16_t)src[sp + 1] << 8);
		sp += 2u;
		if (offset == 0 || offset > dp)
			return false;

		size_t match_len = (size_t)(token & 0x0Fu) + 4u;
		if ((token & 0x0Fu) == 15u)
		{
			uint8_t add;
			do {
				if (sp >= src_sz) return false;
				add = src[sp++];
				match_len += add;
			} while (add == 255u);
		}

		if (dp + match_len > dst_sz)
			return false;

		for (size_t i = 0; i < match_len; i++)
			dst[dp + i] = dst[dp - offset + i];
		dp += match_len;
	}

	return (dp == dst_sz);
}

/*
 * Validate whether a buffer holds a well-formed Broadcom PatchRAM (.hcd) image:
 * sequence of [opcode_lo, opcode_hi, param_len, params...] commands with
 * 0xFC4C (Write_RAM) records terminated by 0xFC4E (Launch_RAM).
 */
static bool validate_hcd_blob(const uint8_t *buf, size_t len, uint32_t *out_cmds)
{
	if (!buf || len < 512u || len > 256u * 1024u)
		return false;

	size_t pos = 0;
	uint32_t cmds = 0;
	uint32_t write_ram_cmds = 0;
	bool saw_launch = false;

	while (pos + 3u <= len)
	{
		uint16_t op = (uint16_t)buf[pos] | ((uint16_t)buf[pos + 1] << 8);
		uint8_t plen = buf[pos + 2];
		if (pos + 3u + plen > len)
			return false;

		if (op == 0xFC4Cu)
		{
			if (plen < 5u)
				return false;
			write_ram_cmds++;
		}
		else if (op == 0xFC4Eu)
		{
			if (plen != 4u)
				return false;
			saw_launch = true;
			cmds++;
			pos += 3u + plen;
			break;
		}
		else if ((op >> 10) != 0x3Fu) /* Must be vendor-specific OGF 0x3F */
		{
			return false;
		}

		cmds++;
		pos += 3u + plen;
	}

	if (out_cmds)
		*out_cmds = cmds;

	return (write_ram_cmds >= 32u && saw_launch && pos == len);
}

/*
 * Scan a raw binary buffer (decompressed .rodata / .data of 010000000000000B)
 * for an embedded Broadcom BCM4356 PatchRAM (.hcd) command stream.
 */
static bool scan_for_hcd_stream(const uint8_t *buf, size_t len,
                                size_t *out_off, size_t *out_len, uint32_t *out_cmds)
{
	if (!buf || len < 4096u)
		return false;

	for (size_t i = 0; i + 16u < len; i++)
	{
		/* Fast filter: Broadcom Write_RAM opcode 0xFC4C -> bytes 0x4C, 0xFC */
		if (buf[i] != 0x4Cu || buf[i + 1] != 0xFCu)
			continue;

		uint8_t first_plen = buf[i + 2];
		if (first_plen < 8u)
			continue;

		size_t pos = i;
		uint32_t write_ram_cnt = 0;
		uint32_t total_cmds = 0;
		bool found_launch = false;

		while (pos + 3u <= len && total_cmds < 4096u)
		{
			uint16_t op = (uint16_t)buf[pos] | ((uint16_t)buf[pos + 1] << 8);
			uint8_t plen = buf[pos + 2];

			if (pos + 3u + plen > len)
				break;

			if (op == 0xFC4Cu)
			{
				if (plen < 5u)
					break;
				/* Verify plausible BCM4356 32-bit internal RAM address (< 0x01000000) */
				uint32_t ram_addr = (uint32_t)buf[pos + 3] |
				                    ((uint32_t)buf[pos + 4] << 8) |
				                    ((uint32_t)buf[pos + 5] << 16) |
				                    ((uint32_t)buf[pos + 6] << 24);
				if (ram_addr > 0x00FFFFFFu)
					break;
				write_ram_cnt++;
			}
			else if (op == 0xFC4Eu)
			{
				if (plen != 4u)
					break;
				pos += 3u + plen;
				total_cmds++;
				found_launch = true;
				break;
			}
			else if (op == 0xFC4Fu || op == 0xFC2Eu || op == 0xFC18u)
			{
				/* Allowed vendor commands inside some HCD images */
			}
			else
			{
				break;
			}

			pos += 3u + plen;
			total_cmds++;
		}

		size_t blob_len = pos - i;
		if (found_launch && write_ram_cnt >= 64u && blob_len >= 8192u && blob_len <= 200u * 1024u)
		{
			*out_off = i;
			*out_len = blob_len;
			if (out_cmds)
				*out_cmds = total_cmds;
			return true;
		}
	}

	return false;
}

/* Recursively scan a mounted FsFileSystem for any .hcd file */
static bool extract_hcd_from_romfs_dir(FsFileSystem *fs, const char *dir_path,
                                       uint8_t **out_buf, size_t *out_size)
{
	FsDir dir;
	if (R_FAILED(fsFsOpenDirectory(fs, dir_path, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &dir)))
		return false;

	FsDirectoryEntry entries[32];
	s64 read_cnt = 0;
	bool found = false;

	while (!found && R_SUCCEEDED(fsDirRead(&dir, &read_cnt, 32, entries)) && read_cnt > 0)
	{
		for (s64 i = 0; i < read_cnt && !found; i++)
		{
			char full[FS_MAX_PATH];
			size_t dir_len  = strlen(dir_path);
			size_t name_len = strlen(entries[i].name);
			if (strcmp(dir_path, "/") == 0)
			{
				if (1u + name_len >= sizeof(full))
					continue;
				full[0] = '/';
				memcpy(full + 1, entries[i].name, name_len + 1u);
			}
			else
			{
				if (dir_len + 1u + name_len >= sizeof(full))
					continue;
				memcpy(full, dir_path, dir_len);
				full[dir_len] = '/';
				memcpy(full + dir_len + 1u, entries[i].name, name_len + 1u);
			}

			if (entries[i].type == FsDirEntryType_Dir)
			{
				found = extract_hcd_from_romfs_dir(fs, full, out_buf, out_size);
			}
			else if (entries[i].type == FsDirEntryType_File &&
			         entries[i].file_size >= 4096 && entries[i].file_size <= 256 * 1024)
			{
				FsFile f;
				if (R_SUCCEEDED(fsFsOpenFile(fs, full, FsOpenMode_Read, &f)))
				{
					uint8_t *tmp = (uint8_t *)malloc((size_t)entries[i].file_size);
					if (tmp)
					{
						u64 br = 0;
						if (R_SUCCEEDED(fsFileRead(&f, 0, tmp, (u64)entries[i].file_size, FsReadOption_None, &br)) &&
						    br == (u64)entries[i].file_size &&
						    validate_hcd_blob(tmp, (size_t)br, NULL))
						{
							*out_buf = tmp;
							*out_size = (size_t)br;
							found = true;
						}
						else
						{
							free(tmp);
						}
					}
					fsFileClose(&f);
				}
			}
		}
	}

	fsDirClose(&dir);
	return found;
}

static bool extract_hcd_from_nso_file(FsFile *f, uint8_t **out_buf, size_t *out_size, uint32_t *out_cmds)
{
	nso_header_t hdr;
	u64 br = 0;
	if (R_FAILED(fsFileRead(f, 0, &hdr, sizeof(hdr), FsReadOption_None, &br)) || br != sizeof(hdr))
		return false;
	if (hdr.magic != 0x304F534Eu) /* "NSO0" */
		return false;

	/* Check .rodata first (most common location), then .data */
	const struct {
		nso_segment_t seg;
		uint32_t      file_sz;
		bool          compressed;
	} segs[2] = {
		{ hdr.ro,   hdr.ro_file_size,   (hdr.flags & (1u << 1)) != 0 },
		{ hdr.data, hdr.data_file_size, (hdr.flags & (1u << 2)) != 0 }
	};

	for (int s = 0; s < 2; s++)
	{
		if (segs[s].seg.size == 0 || segs[s].seg.size > 16u * 1024u * 1024u)
			continue;

		size_t read_sz = segs[s].compressed ? segs[s].file_sz : segs[s].seg.size;
		if (read_sz == 0 || read_sz > 16u * 1024u * 1024u)
			continue;

		uint8_t *raw = (uint8_t *)malloc(read_sz);
		if (!raw)
			continue;

		u64 got = 0;
		if (R_FAILED(fsFileRead(f, segs[s].seg.file_offset, raw, read_sz, FsReadOption_None, &got)) || got != read_sz)
		{
			free(raw);
			continue;
		}

		uint8_t *unpacked = raw;
		size_t unpacked_sz = read_sz;
		if (segs[s].compressed)
		{
			unpacked = (uint8_t *)malloc(segs[s].seg.size);
			if (!unpacked)
			{
				free(raw);
				continue;
			}
			bool ok = lz4_decompress_block(raw, read_sz, unpacked, segs[s].seg.size);
			free(raw);
			if (!ok)
			{
				free(unpacked);
				continue;
			}
			unpacked_sz = segs[s].seg.size;
		}

		size_t off = 0, blen = 0;
		uint32_t cmds = 0;
		if (scan_for_hcd_stream(unpacked, unpacked_sz, &off, &blen, &cmds))
		{
			uint8_t *res = (uint8_t *)malloc(blen);
			if (res)
			{
				memcpy(res, unpacked + off, blen);
				free(unpacked);
				*out_buf = res;
				*out_size = blen;
				if (out_cmds) *out_cmds = cmds;
				return true;
			}
		}

		free(unpacked);
	}

	return false;
}

static bool extract_bcm4356_hcd(bool force, uint32_t *out_size, uint32_t *out_crc, char *status_msg, size_t msg_sz)
{
	/* Check existing valid HCD if not forcing */
	if (!force)
	{
		FILE *fp = fopen(HCD_OUTPUT_PATH, "rb");
		if (fp)
		{
			fseek(fp, 0, SEEK_END);
			long fsz = ftell(fp);
			fseek(fp, 0, SEEK_SET);
			if (fsz >= 512 && fsz <= 256 * 1024)
			{
				uint8_t *buf = (uint8_t *)malloc((size_t)fsz);
				if (buf && fread(buf, 1, (size_t)fsz, fp) == (size_t)fsz)
				{
					uint32_t cmds = 0;
					if (validate_hcd_blob(buf, (size_t)fsz, &cmds))
					{
						*out_size = (uint32_t)fsz;
						*out_crc  = crc32_calc(buf, (size_t)fsz);
						snprintf(status_msg, msg_sz, "Already present & valid (%u B, %u cmds)", *out_size, cmds);
						free(buf);
						fclose(fp);
						return true;
					}
				}
				free(buf);
			}
			fclose(fp);
		}
	}

	uint8_t *hcd_buf = NULL;
	size_t   hcd_sz  = 0;
	uint32_t hcd_cmds = 0;

	/* Method 1: Mount bluetooth sysmodule (010000000000000B) via NCM + fsldr ExeFS / RomFS */
	Result rc = ncmInitialize();
	if (R_SUCCEEDED(rc))
	{
		NcmContentMetaDatabase meta_db;
		NcmContentStorage cs;
		if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&meta_db, NcmStorageId_BuiltInSystem)) &&
		    R_SUCCEEDED(ncmOpenContentStorage(&cs, NcmStorageId_BuiltInSystem)))
		{
			NcmContentMetaKey meta_key;
			NcmContentId cid;
			char nca_path[FS_MAX_PATH];
			memset(nca_path, 0, sizeof(nca_path));

			if (R_SUCCEEDED(ncmContentMetaDatabaseGetLatestContentMetaKey(&meta_db, &meta_key, BT_SYSMODULE_TID)) &&
			    R_SUCCEEDED(ncmContentMetaDatabaseGetContentIdByType(&meta_db, &cid, &meta_key, NcmContentType_Program)) &&
			    R_SUCCEEDED(ncmContentStorageGetPath(&cs, nca_path, sizeof(nca_path), &cid)))
			{
				/* 1a: Try RomFS first */
				FsFileSystem romfs;
				if (R_SUCCEEDED(fsOpenFileSystemWithId(&romfs, BT_SYSMODULE_TID, FsFileSystemType_ContentData,
				                                       nca_path, FsContentAttributes_All)))
				{
					extract_hcd_from_romfs_dir(&romfs, "/", &hcd_buf, &hcd_sz);
					fsFsClose(&romfs);
				}

				/* 1b: Try ExeFS /main (NSO0 .rodata/.data) via fsldr */
				if (!hcd_buf && R_SUCCEEDED(fsldrInitialize()))
				{
					FsCodeInfo cinfo;
					FsFileSystem exefs;
					if (R_SUCCEEDED(fsldrOpenCodeFileSystem(&cinfo, BT_SYSMODULE_TID, NcmStorageId_BuiltInSystem,
					                                        nca_path, FsContentAttributes_All, &exefs)))
					{
						FsFile main_f;
						if (R_SUCCEEDED(fsFsOpenFile(&exefs, "/main", FsOpenMode_Read, &main_f)))
						{
							extract_hcd_from_nso_file(&main_f, &hcd_buf, &hcd_sz, &hcd_cmds);
							fsFileClose(&main_f);
						}
						fsFsClose(&exefs);
					}
					fsldrExit();
				}
			}

			ncmContentStorageClose(&cs);
			ncmContentMetaDatabaseClose(&meta_db);
		}
		ncmExit();
	}

	if (!hcd_buf || hcd_sz == 0)
	{
		snprintf(status_msg, msg_sz,
		         "Auto-extract unavailable on this HOS build (copy BCM4356 .hcd to %s)",
		         HCD_OUTPUT_PATH);
		return false;
	}

	mkdir_p(STRATOS_BT_DIR);
	FILE *out = fopen(HCD_OUTPUT_PATH, "wb");
	if (!out)
	{
		free(hcd_buf);
		snprintf(status_msg, msg_sz, "Failed writing %s (errno=%d)", HCD_OUTPUT_PATH, errno);
		return false;
	}

	size_t written = fwrite(hcd_buf, 1, hcd_sz, out);
	fclose(out);

	if (written != hcd_sz)
	{
		free(hcd_buf);
		snprintf(status_msg, msg_sz, "Short write on %s", HCD_OUTPUT_PATH);
		return false;
	}

	*out_size = (uint32_t)hcd_sz;
	*out_crc  = crc32_calc(hcd_buf, hcd_sz);
	free(hcd_buf);
	snprintf(status_msg, msg_sz, "Extracted from HOS 010000000000000B (%u B, %u cmds, CRC 0x%08X)",
	         *out_size, hcd_cmds, *out_crc);
	return true;
}

/*
 * Safely enable enable_external_bluetooth_db = u8!0x1 in system_settings.ini
 * while preserving all existing sections/keys and saving a .bak backup.
 */
static bool ensure_system_settings_ini(char *status_msg, size_t msg_sz)
{
	FILE *fp = fopen(SYS_SETTINGS_PATH, "rb");
	if (!fp)
	{
		snprintf(status_msg, msg_sz, "Missing %s (Atmosphere default)", SYS_SETTINGS_PATH);
		return false;
	}

	fseek(fp, 0, SEEK_END);
	long fsz = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	if (fsz <= 0 || fsz > 128 * 1024)
	{
		fclose(fp);
		snprintf(status_msg, msg_sz, "Unexpected size for system_settings.ini");
		return false;
	}

	char *buf = (char *)malloc((size_t)fsz + 1u);
	if (!buf)
	{
		fclose(fp);
		return false;
	}
	size_t rd = fread(buf, 1, (size_t)fsz, fp);
	fclose(fp);
	buf[rd] = '\0';

	/* Already enabled? */
	if (strstr(buf, "enable_external_bluetooth_db = u8!0x1") != NULL ||
	    strstr(buf, "enable_external_bluetooth_db=u8!0x1") != NULL)
	{
		free(buf);
		snprintf(status_msg, msg_sz, "Already enabled (enable_external_bluetooth_db = u8!0x1)");
		return true;
	}

	/* Create backup if not already present */
	FILE *bak_chk = fopen(SYS_SETTINGS_BAK_PATH, "rb");
	if (!bak_chk)
	{
		FILE *bak = fopen(SYS_SETTINGS_BAK_PATH, "wb");
		if (bak)
		{
			fwrite(buf, 1, rd, bak);
			fclose(bak);
		}
	}
	else
	{
		fclose(bak_chk);
	}

	/* Insert inside [atmosphere] right before [lm] or next section */
	char *ams_sec = strstr(buf, "[atmosphere]");
	const char *insert_line = "\n; StratosNX Boot Menu Bluetooth DB sync\nenable_external_bluetooth_db = u8!0x1\n";

	FILE *out = fopen(SYS_SETTINGS_PATH, "wb");
	if (!out)
	{
		free(buf);
		snprintf(status_msg, msg_sz, "Cannot write system_settings.ini");
		return false;
	}

	if (ams_sec)
	{
		char *next_sec = strstr(ams_sec + 12, "\n[");
		if (next_sec)
		{
			size_t prefix = (size_t)(next_sec - buf);
			fwrite(buf, 1, prefix, out);
			fwrite(insert_line, 1, strlen(insert_line), out);
			fwrite(next_sec, 1, rd - prefix, out);
		}
		else
		{
			fwrite(buf, 1, rd, out);
			fwrite(insert_line, 1, strlen(insert_line), out);
		}
	}
	else
	{
		fwrite(buf, 1, rd, out);
		const char *sec_hdr = "\n[atmosphere]\nenable_external_bluetooth_db = u8!0x1\n";
		fwrite(sec_hdr, 1, strlen(sec_hdr), out);
	}

	fclose(out);
	free(buf);
	snprintf(status_msg, msg_sz, "Enabled & backed up to system_settings.ini.bak (reboot AMS once)");
	return true;
}

static const char *classify_controller(const SetSysBluetoothDevicesSettings *e)
{
	if (e->vid == NINTENDO_VID)
	{
		switch (e->pid)
		{
		case PID_JOYCON_L:        return "Joy-Con (L)";
		case PID_JOYCON_R:        return "Joy-Con (R)";
		case PID_PRO_CONTROLLER:  return "Pro Controller";
		case PID_JOYCON_GRIP:     return "Charging Grip";
		case PID_SNES_CONTROLLER: return "SNES Controller";
		case PID_N64_CONTROLLER:  return "N64 Controller";
		default:                  return "Nintendo BT";
		}
	}
	const char *nm = (e->name2[0] != '\0') ? e->name2 : e->name.name;
	if (strstr(nm, "Joy-Con (L)")) return "Joy-Con (L)";
	if (strstr(nm, "Joy-Con (R)")) return "Joy-Con (R)";
	if (strstr(nm, "Pro Controller")) return "Pro Controller";
	return "Other BT Device";
}

static void run_preparation(bool force_hcd)
{
	consoleClear();
	printf("======================================================================\n");
	printf("   StratosBTPrep v1.0 - StratosNX Boot Menu Bluetooth Setup Utility   \n");
	printf("======================================================================\n\n");

	mkdir_p(STRATOS_BT_DIR);

	/* 1. Ensure system_settings.ini enables Atmosphere external BT DB */
	char ini_msg[160] = {0};
	bool ini_ok = ensure_system_settings_ini(ini_msg, sizeof(ini_msg));
	printf("[1/4] system_settings.ini : %s\n      %s\n\n", ini_ok ? "OK" : "WARN", ini_msg);

	/* 2. Get Console BD_ADDR via set:cal (safe official service, no BIS decrypt) */
	uint8_t bd_addr[6] = {0};
	bool bd_ok = false;
	if (R_SUCCEEDED(setcalInitialize()))
	{
		SetCalBdAddress cal_bd;
		memset(&cal_bd, 0, sizeof(cal_bd));
		if (R_SUCCEEDED(setcalGetBdAddress(&cal_bd)))
		{
			memcpy(bd_addr, cal_bd.bd_addr, 6);
			bd_ok = (bd_addr[0] | bd_addr[1] | bd_addr[2] | bd_addr[3] | bd_addr[4] | bd_addr[5]) != 0;
		}
		setcalExit();
	}

	if (!bd_ok && R_SUCCEEDED(btdrvInitialize()))
	{
		BtdrvAdapterProperty prop;
		memset(&prop, 0, sizeof(prop));
		if (R_SUCCEEDED(btdrvGetAdapterProperty(BtdrvAdapterPropertyType_Address, &prop)) &&
		    prop.size >= 6)
		{
			memcpy(bd_addr, prop.data, 6);
			bd_ok = (bd_addr[0] | bd_addr[1] | bd_addr[2] | bd_addr[3] | bd_addr[4] | bd_addr[5]) != 0;
		}
		btdrvExit();
	}

	printf("[2/4] Console BD_ADDR     : %s (%02X:%02X:%02X:%02X:%02X:%02X)\n\n",
	       bd_ok ? "OK" : "FAILED",
	       bd_addr[0], bd_addr[1], bd_addr[2], bd_addr[3], bd_addr[4], bd_addr[5]);

	/* 3. Read paired controllers from set:sys & mirror to bluetooth_devices.db */
	static SetSysBluetoothDevicesSettings entries[BT_DB_MAX_ENTRIES];
	memset(entries, 0, sizeof(entries));
	s32 total_entries = 0;
	bool db_ok = false;

	if (R_SUCCEEDED(setsysInitialize()))
	{
		if (R_SUCCEEDED(setsysGetBluetoothDevicesSettings(&total_entries, entries, BT_DB_MAX_ENTRIES)))
		{
			if (total_entries < 0) total_entries = 0;
			if (total_entries > BT_DB_MAX_ENTRIES) total_entries = BT_DB_MAX_ENTRIES;

			/* Write exact Atmosphere external BT DB format: u64 count + entries[] */
			mkdir_p("sdmc:/atmosphere");
			FILE *dbf = fopen(BT_DB_PATH, "wb");
			if (dbf)
			{
				uint64_t cnt64 = (uint64_t)total_entries;
				size_t w1 = fwrite(&cnt64, sizeof(cnt64), 1, dbf);
				size_t w2 = (total_entries > 0)
					? fwrite(entries, sizeof(SetSysBluetoothDevicesSettings), (size_t)total_entries, dbf)
					: 0;
				fclose(dbf);
				db_ok = (w1 == 1 && w2 == (size_t)total_entries);
			}
		}
		setsysExit();
	}

	printf("[3/4] Paired BT Database  : %s (%d entries -> %s)\n",
	       db_ok ? "OK" : "FAILED", (int)total_entries, BT_DB_PATH);

	int switch_ctrls = 0;
	for (s32 i = 0; i < total_entries; i++)
	{
		const SetSysBluetoothDevicesSettings *e = &entries[i];
		const char *kind = classify_controller(e);
		bool has_key = (e->link_key_present != 0);
		if (e->vid == NINTENDO_VID) switch_ctrls++;
		if (i < 10)
		{
			printf("      #%02d [%02X:%02X:%02X:%02X:%02X:%02X] %-15s VID=%04X PID=%04X Key=%s\n",
			       (int)i,
			       e->addr.address[0], e->addr.address[1], e->addr.address[2],
			       e->addr.address[3], e->addr.address[4], e->addr.address[5],
			       kind, (unsigned)e->vid, (unsigned)e->pid,
			       has_key ? "OK" : "NO");
		}
	}
	if (total_entries > 10)
		printf("      ... (%d additional entries omitted)\n", (int)(total_entries - 10));
	printf("      Nintendo controllers detected: %d\n\n", switch_ctrls);

	/* 4. Extract BCM4356 PatchRAM .hcd firmware from 010000000000000B */
	uint32_t hcd_size = 0;
	uint32_t hcd_crc  = 0;
	char hcd_msg[192] = {0};
	bool hcd_ok = extract_bcm4356_hcd(force_hcd, &hcd_size, &hcd_crc, hcd_msg, sizeof(hcd_msg));
	printf("[4/4] BCM4356 Firmware    : %s\n      %s\n\n", hcd_ok ? "OK" : "WARN", hcd_msg);

	/* Detect console hardware type via spl */
	uint8_t hw_type = 0xFFu;
	if (R_SUCCEEDED(splInitialize()))
	{
		u64 hw = 0;
		if (R_SUCCEEDED(splGetConfig(SplConfigItem_HardwareType, &hw)))
			hw_type = (uint8_t)hw;
		splExit();
	}

	/* Write host_info.bin with CRC32 */
	stratos_bt_host_info_t info;
	memset(&info, 0, sizeof(info));
	info.magic      = STRATOS_BT_HOST_INFO_MAGIC;
	info.version    = STRATOS_BT_HOST_INFO_VERSION;
	memcpy(info.bd_addr, bd_addr, 6);
	info.hw_type    = hw_type;
	info.flags      = (bd_ok ? STRATOS_BT_HOST_FLAG_BDADDR_VALID : 0u) |
	                  (hcd_ok ? STRATOS_BT_HOST_FLAG_HCD_VALID : 0u) |
	                  (db_ok ? STRATOS_BT_HOST_FLAG_DB_SYNCED : 0u);
	info.hcd_size   = hcd_size;
	info.hcd_crc32  = hcd_crc;
	info.db_entries = (uint32_t)total_entries;
	info.crc32      = crc32_calc(&info, sizeof(info) - sizeof(info.crc32));

	bool host_ok = false;
	FILE *hf = fopen(HOST_INFO_PATH, "wb");
	if (hf)
	{
		host_ok = (fwrite(&info, sizeof(info), 1, hf) == 1);
		fclose(hf);
	}

	printf("----------------------------------------------------------------------\n");
	printf("Host metadata saved : %s -> %s\n", host_ok ? "OK" : "FAILED", HOST_INFO_PATH);
	printf("Status              : %s\n",
	       (bd_ok && db_ok && host_ok) ? "READY for StratosNX Stage 2 Boot Menu!" : "Check warnings above.");
	printf("----------------------------------------------------------------------\n");
	printf("[A] Re-sync pairings & metadata   [Y] Force re-extract .hcd   [+] Exit\n");
	consoleUpdate(NULL);
}

int main(int argc, char **argv)
{
	(void)argc;
	(void)argv;

	consoleInit(NULL);
	padConfigureInput(1, HidNpadStyleSet_NpadStandard);
	PadState pad;
	padInitializeDefault(&pad);

	run_preparation(false);

	while (appletMainLoop())
	{
		padUpdate(&pad);
		u64 kDown = padGetButtonsDown(&pad);

		if (kDown & HidNpadButton_Plus)
			break;
		if (kDown & HidNpadButton_A)
			run_preparation(false);
		if (kDown & HidNpadButton_Y)
			run_preparation(true);

		consoleUpdate(NULL);
	}

	consoleExit(NULL);
	return 0;
}
