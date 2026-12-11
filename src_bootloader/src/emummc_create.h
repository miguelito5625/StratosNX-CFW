/*
 * StratosNX-CFW Bootloader - Hekate-compatible RAW emuMMC scanner & creator
 * Supports both FULL (1:1) and RESIZED (>= 10 GB, BIS FAT32 USER) emuMMC on
 * Erista (T210) and Mariko V2 / Lite / OLED (T210B01) up to HOS 23.0.1.
 */
#ifndef _STRATOS_EMUMMC_CREATE_H_
#define _STRATOS_EMUMMC_CREATE_H_

#include <utils/types.h>

#define EMUMMC_MAX_CANDIDATES 5

/* ~9.30 GiB / 9.98 GB decimal: accepts both 10 GB decimal and 10 GiB binary partitions. */
#define EMUMMC_MIN_PART_SECTORS   19500000u
#define EMUMMC_PROTECTIVE_SECTORS 0x8000u   /* 16 MiB Hekate protective offset */
#define EMUMMC_BOOT_SECTORS       0x2000u   /* 4 MiB per BOOT0 / BOOT1 */
#define EMUMMC_OVERHEAD_SECTORS   0xC000u   /* 16 MiB + 4 MiB + 4 MiB */

typedef enum _emummc_cand_kind_t
{
	EMUMMC_CAND_PROTECTED = 0,
	EMUMMC_CAND_FORMATTED,
	EMUMMC_CAND_TOO_SMALL,
	EMUMMC_CAND_INVALID,
	EMUMMC_CAND_VALID_RESIZED,
	EMUMMC_CAND_VALID_FULL
} emummc_cand_kind_t;

typedef struct _emummc_part_candidate_t
{
	u8                 mbr_idx;         /* 0..3 (for unallocated, target free MBR slot 1..3) */
	u8                 part_type;       /* Original MBR type byte (0x00 for unallocated) */
	bool               is_unallocated;  /* True if unallocated space (will create MBR 0xE0 entry) */
	bool               selectable;      /* True iff safe unformatted/unallocated >= 10 GB */
	bool               has_prev_emummc; /* True if an old EFI PART exists inside raw partition */
	u32                start_sct;       /* Partition start LBA on microSD */
	u32                size_sct;        /* Partition sector count */
	u32                resized_cnt;     /* 0 = FULL eMMC copy; >0 = resized GPP sector count */
	emummc_cand_kind_t kind;
	char               title[24];       /* e.g. "PART 1" or "SIN ASIG." */
	char               status[48];      /* Human-readable status / reason */
} emummc_part_candidate_t;

typedef struct _emummc_scan_result_t
{
	bool                    sd_ok;
	bool                    emmc_ok;
	bool                    is_pure_gpt;
	u32                     sd_total_sct;
	u32                     emmc_total_sct;
	u32                     emmc_size_safe;
	u32                     count;
	u32                     selectable_count;
	emummc_part_candidate_t items[EMUMMC_MAX_CANDIDATES];
	char                    err_msg[96];
} emummc_scan_result_t;

typedef enum _emummc_step_t
{
	EMUMMC_STEP_INIT = 0,
	EMUMMC_STEP_CLEAR_HDR,
	EMUMMC_STEP_BOOT0,
	EMUMMC_STEP_BOOT1,
	EMUMMC_STEP_GPP,
	EMUMMC_STEP_FORMAT_USER,
	EMUMMC_STEP_WRITE_GPT,
	EMUMMC_STEP_SAVE_CFG,
	EMUMMC_STEP_DONE
} emummc_step_t;

typedef struct _emummc_progress_t
{
	emummc_step_t step;
	u32           overall_pct; /* 0..100 */
	u32           copied_mb;
	u32           total_mb;
	u32           elapsed_ms;
	u32           speed_kbs;
	bool          is_resized;
	char          detail[96];
} emummc_progress_t;

/* Callback invoked during creation. Return false to request safe cancellation. */
typedef bool (*emummc_progress_cb_t)(const emummc_progress_t *prog, void *user_ctx);

typedef struct _emummc_create_result_t
{
	bool ok;
	bool cancelled;
	u32  part_idx;
	u32  sector_start;
	u32  elapsed_s;
	bool is_resized;
	u32  emummc_mb;
	char path[32];
	char err_msg[96];
} emummc_create_result_t;

/* Scans microSD MBR partitions and unallocated space, plus internal eMMC capacity. */
bool emummc_scan_partitions(emummc_scan_result_t *out);

/* Creates RAW emuMMC (FULL or RESIZED) following Hekate's exact procedure and enables it. */
bool emummc_create_raw(const emummc_part_candidate_t *cand,
                       emummc_progress_cb_t cb, void *cb_ctx,
                       emummc_create_result_t *out_res);

#endif /* _STRATOS_EMUMMC_CREATE_H_ */
