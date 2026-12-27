#ifndef VGC_SDMON_H
#define VGC_SDMON_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VGC_SDMON_MAGIC     0x4E4D4453u /* 'SDMN' */
#define VGC_SDMON_VERSION   1u
#define VGC_SDMON_MAX_PROCS 32u

enum VgcSdMonOp {
    VGC_SDMON_OP_NONE    = 0,
    VGC_SDMON_OP_MOUNT   = 1,
    VGC_SDMON_OP_OPEN    = 2,
    VGC_SDMON_OP_READ    = 3,
    VGC_SDMON_OP_WRITE   = 4,
    VGC_SDMON_OP_OPENDIR = 5,
    VGC_SDMON_OP_STAT    = 6,
    VGC_SDMON_OP_COMMIT  = 7,
    VGC_SDMON_OP_CREATE  = 8,
    VGC_SDMON_OP_DELETE  = 9,
    VGC_SDMON_OP_RENAME  = 10,
};

#define VGC_SDMON_FLAG_USB_OVERLAY    (1u << 0)
#define VGC_SDMON_FLAG_DEEP_MONITORED (1u << 1)

#pragma pack(push, 1)
typedef struct {
    uint64_t program_id;
    uint32_t active_fsp_sessions;
    uint32_t active_sd_handles;
    uint32_t in_flight_ops;
    uint32_t ops_per_sec;
    uint64_t total_ops;
    uint64_t total_sd_mounts;
    uint64_t read_bytes;
    uint64_t write_bytes;
    uint64_t last_tick;
    uint8_t  last_op;
    uint8_t  flags;
    uint8_t  pad[6];
    char     last_path[48];
} VgcSdMonProcEntry;

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint64_t snapshot_tick;
    uint32_t deep_trace_enabled;
    uint32_t usb_notify_seq;
    uint32_t total_fsp_sessions;
    uint32_t total_sd_handles;
    uint32_t total_in_flight;
    uint32_t total_ops_per_sec;
    uint32_t active_proc_count;
    uint32_t entry_count;
    VgcSdMonProcEntry entries[VGC_SDMON_MAX_PROCS];
} VgcSdMonSnapshot;
#pragma pack(pop)

static inline const char *vgcSdMonOpName(uint8_t op) {
    switch (op) {
        case VGC_SDMON_OP_MOUNT:   return "MOUNT";
        case VGC_SDMON_OP_OPEN:    return "OPEN";
        case VGC_SDMON_OP_READ:    return "READ";
        case VGC_SDMON_OP_WRITE:   return "WRITE";
        case VGC_SDMON_OP_OPENDIR: return "DIR";
        case VGC_SDMON_OP_STAT:    return "STAT";
        case VGC_SDMON_OP_COMMIT:  return "COMMIT";
        case VGC_SDMON_OP_CREATE:  return "CREATE";
        case VGC_SDMON_OP_DELETE:  return "DEL";
        case VGC_SDMON_OP_RENAME:  return "REN";
        default:                   return "-";
    }
}

static inline const char *vgcSdMonFriendlyName(uint64_t pid) {
    switch (pid) {
        case 0x0100000000000000ULL: return "fs";
        case 0x0100000000000001ULL: return "loader";
        case 0x0100000000000002ULL: return "ncm";
        case 0x0100000000000003ULL: return "pm";
        case 0x0100000000000004ULL: return "sm";
        case 0x0100000000000015ULL: return "boot";
        case 0x0100000000000016ULL: return "spl";
        case 0x010000000000001EULL: return "am";
        case 0x010000000000001FULL: return "ns";
        case 0x0100000000000025ULL: return "nim";
        case 0x010000000000002BULL: return "erpt";
        case 0x0100000000000036ULL: return "creport";
        case 0x010000000000003BULL: return "glue";
        case 0x0100000000001000ULL: return "HomeNX-Daemon";
        case 0x010000000000100DULL: return "HomeNX-Menu";
        case 0x010000000000BD00ULL: return "MissionCtrl";
        case 0x010041544D530000ULL: return "ams_mitm";
        case 0x420000000000000BULL: return "sys-patch";
        case 0x4200000000000562ULL: return "vgc_sysmod";
        case 0x420000000007E51AULL: return "nx-ovlloader";
        case 0x050000BADDAD0000ULL: return "Tinfoil";
        case 0x055843494C440000ULL: return "XCI-Loader-V2";
        default:                    return NULL;
    }
}

#ifdef __cplusplus
}
#endif

#endif /* VGC_SDMON_H */
