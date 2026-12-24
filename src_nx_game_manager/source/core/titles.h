#ifndef NXGM_TITLES_H
#define NXGM_TITLES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <switch.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TITLE_ICON_DIM       128
#define TITLE_MAX_GAMES      512
#define TITLE_MAX_NCAS       512
#define TITLE_MAX_RIGHTS     128
#define TITLE_MIN_SIZE_BYTES (500ULL * 1024ULL * 1024ULL) /* Only display games strictly > 500 MB */

typedef enum {
    TITLE_LOC_SD   = 0,
    TITLE_LOC_NAND = 1,
    TITLE_LOC_BOTH = 2
} TitleInstallLoc;

typedef struct {
    u64             application_id;
    char            name[256];
    char            publisher[128];
    char            display_version[32];  /* e.g. "v1.2.1" */
    u32             base_version;
    u32             update_version;
    bool            has_update;
    bool            has_dlc;
    u32             dlc_count;

    TitleInstallLoc location;
    bool            base_on_nand;
    bool            has_any_nand;
    bool            has_any_sd;

    u64             base_bytes;
    u64             update_bytes;
    u64             dlc_bytes;
    u64             total_bytes;
    u64             xci_required_bytes;

    u32             base_nca_count;
    u32             update_nca_count;
    u32             dlc_nca_count;
    u32             total_nca_count;
    u32             unique_rights_count;
    bool            is_host_override;     /* True if this game was launched holding R (Title Override) to open NX Game Manager */

    bool            has_icon;
    u32            *icon_rgba;            /* Heap allocated TITLE_ICON_DIM * TITLE_ICON_DIM RGBA8888 */
} InstalledGame;

typedef struct {
    InstalledGame *games;
    u32            count;
    u32            capacity;
} GameCatalog;

/* Detailed content entry collected on-demand for XCI building */
typedef struct {
    NcmStorageId    storage_id;
    NcmContentId    content_id;
    u8              content_type;         /* NcmContentType */
    u8              meta_type;            /* NcmContentMetaType */
    u64             size;
    bool            has_rights_id;
    FsRightsId      rights_id;
    u8              key_generation;
    char            hfs0_name[64];        /* "<32-hex>.nca" or "<32-hex>.cnmt.nca" */
} GameNcaItem;

typedef struct {
    u64             application_id;
    GameNcaItem    *ncas;
    u32             nca_count;
    FsRightsId      unique_rights[TITLE_MAX_RIGHTS];
    u8              rights_key_gen[TITLE_MAX_RIGHTS];
    u32             rights_count;
    u64             total_nca_bytes;
} GameContentList;

/* Initializes ns and ncm services (logs exact libnx Result codes). */
bool titles_init(void);

/* Closes ns and ncm services cleanly. */
void titles_exit(void);

/* Frees all dynamically allocated memory inside a GameCatalog. */
void titles_catalog_free(GameCatalog *cat);

/* Scans NAND and MicroSD for installed applications (base + updates + DLCs + NACP + icons). */
bool titles_scan_installed(GameCatalog *cat);

/* Collects the exact list of installed NCAs and unique RightsIds for one application (for XCI dump). */
bool titles_collect_contents(u64 application_id, GameContentList *out_list);

/* Frees a GameContentList. */
void titles_content_list_free(GameContentList *list);

/* Uninstalls the application's Base/Update/DLC content from NAND/SD WITHOUT deleting user save data. */
bool titles_uninstall_game(u64 application_id, char *out_err, size_t out_err_sz);

/* Returns the base ApplicationId of the game used with (R) Title Override to launch this app (0 if none / Album mode). */
u64 titles_get_host_override_app_id(void);

/* Formats TitleInstallLoc to user-facing string ("NAND", "SD Card", "NAND / SD"). */
const char *titles_location_str(TitleInstallLoc loc);

/* Formats a 16-byte ID (NcmContentId or FsRightsId) to 32 lowercase hex chars. */
void titles_hex16_lower(const u8 id[16], char out[33]);

/* Extracts title & publisher from a raw NacpStruct (supports HOS 20.0.0+ DEFLATE compressed titles). */
void titles_extract_nacp_info(NacpStruct *nacp,
                              char *out_name, size_t out_name_sz,
                              char *out_author, size_t out_author_sz);

#ifdef __cplusplus
}
#endif

#endif /* NXGM_TITLES_H */
