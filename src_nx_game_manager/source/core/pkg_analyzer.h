#ifndef NXXC_PKG_ANALYZER_H
#define NXXC_PKG_ANALYZER_H

#include "file_browser.h"
#include "titles.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <switch.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PKG_MAX_GROUPS          32
#define PKG_MAX_SOURCE_ENTRIES  512
#define PKG_MAX_WARNINGS        32

typedef enum {
    PKG_ROLE_UNKNOWN = 0,
    PKG_ROLE_BASE    = 1,
    PKG_ROLE_UPDATE  = 2,
    PKG_ROLE_DLC     = 3
} PkgContentRole;

/* One physical NCA/NCZ/TIK/CERT entry inside a source .nsp/.nsz/.xci/.xcz file */
typedef struct {
    char          source_path[640];
    char          output_name[64];     /* Final HFS0 name inside Super XCI (.ncz renamed to .nca) */
    u64           abs_offset;          /* Absolute byte offset inside source_path */
    u64           raw_size;            /* Stored byte size inside source_path */
    u64           uncompressed_size;   /* Final byte size inside output XCI (exact for NCZ too) */
    bool          is_ncz;
    bool          is_ticket_or_cert;
    bool          is_delta_fragment;
    u8            nca_content_type;    /* 0=Meta,1=Program,2=Data,3=Control,4=Html,5=Legal,6=Delta,0xFF=unknown */
    PkgContentRole owner_role;
    u64           owner_title_id;
    u32           owner_version;
} SuperXciSourceEntry;

typedef struct {
    char full_path[640];
    u64  size_bytes;
} SuperXciSourceFileRef;

typedef struct {
    u64                  base_title_id;
    char                 game_name[256];
    char                 display_version[32];

    bool                 has_base;
    bool                 has_update;
    u32                  base_version;
    u32                  update_version;
    u32                  dlc_count;
    u64                  dlc_ids[64];

    u32                  source_file_count;
    SuperXciSourceFileRef *source_files;
    u32                  source_file_ref_count;
    u32                  source_file_ref_cap;
    bool                 has_ncz_streams;
    bool                 blocked_no_base;
    char                 block_reason[256];

    /* Deduplicated entries ready to write into the Super XCI Secure HFS0 partition */
    SuperXciSourceEntry *entries;
    u32                  entry_count;
    u32                  entry_cap;
    u64                  estimated_xci_bytes;
} SuperXciGroup;

typedef struct {
    SuperXciGroup groups[PKG_MAX_GROUPS];
    u32           group_count;

    u32           valid_group_count;
    u32           blocked_group_count;
    u64           total_required_bytes; /* Sum of estimated_xci_bytes across VALID groups only */

    char          warnings[PKG_MAX_WARNINGS][256];
    u32           warning_count;
} SuperXciAnalysis;

/* Releases all dynamically allocated memory inside a SuperXciAnalysis. */
void pkg_analysis_free(SuperXciAnalysis *an);

/* Deep-copies a SuperXciAnalysis (so background builder owns its own copy safely). */
bool pkg_analysis_clone(SuperXciAnalysis *dst, const SuperXciAnalysis *src);

/* Inspects all selected .nsp/.nsz/.xci/.xcz files, classifies Base/Update/DLC via CNMT/NACP/tik,
 * groups by Base Title ID, and enforces mandatory Base presence per Super XCI. */
bool pkg_analyze_selection(const FileSelectionList *sel,
                           const GameCatalog *installed_catalog,
                           SuperXciAnalysis *out);

#ifdef __cplusplus
}
#endif

#endif /* NXXC_PKG_ANALYZER_H */
