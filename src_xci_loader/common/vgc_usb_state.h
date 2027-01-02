#ifndef VGC_USB_STATE_H
#define VGC_USB_STATE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VGC_USB_STATE_PATH         "sdmc:/atmosphere/vgc_usb_state.bin"
#define VGC_USB_STATE_MAGIC        0x55534256u /* 'VBSU' */
#define VGC_USB_STATE_VERSION      1u
#define VGC_USB_MAX_VOLUMES        8
#define VGC_USB_MAX_FILES          64

/* Lista extendida de archivos XCI USB (compatible hacia atras: vgc_usb_state.bin mantiene 64 entradas intactas) */
#define VGC_USB_EXT_FILES_PATH     "sdmc:/atmosphere/vgc_usb_files.bin"
#define VGC_USB_EXT_FILES_MAGIC    0x32464256u /* 'VBF2' */
#define VGC_USB_EXT_FILES_VERSION  1u
#define VGC_USB_EXT_MAX_FILES      256

typedef enum {
    VGC_USB_FS_NONE        = 0,
    VGC_USB_FS_EXFAT       = 1, /* Soportado */
    VGC_USB_FS_NTFS        = 2, /* Soportado */
    VGC_USB_FS_FAT32       = 3, /* NO soportado -> avisar al usuario */
    VGC_USB_FS_FAT12_16    = 4, /* NO soportado -> avisar al usuario */
    VGC_USB_FS_UNSUPPORTED = 5  /* Otros sistemas de archivos */
} VgcUsbFsType;

#pragma pack(push, 1)

typedef struct {
    char     mount_name[16];     /* "usb0:" .. "usb7:" (vacio si fue rechazado) */
    char     label[64];          /* Fabricante + producto del dispositivo USB */
    uint64_t capacity_bytes;     /* Capacidad total de la particion/unidad */
    uint8_t  fs_type;            /* VgcUsbFsType */
    uint8_t  usable;             /* 1 = NTFS/exFAT montado, 0 = rechazado (ej. FAT32) */
    uint8_t  pad[6];
} VgcUsbVolumeInfo;

typedef struct {
    char     path[256];          /* "usb0:/games/Juego.xci" o "usb0:/Juego.xci" */
    char     filename[128];      /* "Juego.xci" */
    uint64_t size_bytes;         /* Tamano exacto 64-bit */
    uint8_t  fs_type;            /* VGC_USB_FS_EXFAT o VGC_USB_FS_NTFS */
    uint8_t  vol_index;          /* Indice en volumes[] */
    uint8_t  pad[6];
} VgcUsbFileEntry;

typedef struct {
    uint32_t magic;              /* VGC_USB_STATE_MAGIC */
    uint32_t version;            /* VGC_USB_STATE_VERSION */
    uint32_t generation;         /* Contador monotonico por cada conexion/desconexion */
    uint8_t  usb_service_ready;  /* 1 si usb:hs inicializo correctamente */
    uint8_t  device_connected;   /* 1 si hay al menos un UMS fisico conectado */
    uint8_t  has_fat32_usb;      /* 1 si se detecto particion FAT32/FAT16/FAT12 rechazada */
    uint8_t  has_usable_usb;     /* 1 si hay al menos un volumen NTFS/exFAT montado */
    uint32_t volume_count;
    uint32_t file_count;
    char     fat32_device_name[64];
    VgcUsbVolumeInfo volumes[VGC_USB_MAX_VOLUMES];
    VgcUsbFileEntry  files[VGC_USB_MAX_FILES];
} VgcUsbStateFile;

typedef struct {
    uint32_t magic;              /* VGC_USB_EXT_FILES_MAGIC ('VBF2') */
    uint32_t version;            /* VGC_USB_EXT_FILES_VERSION (1) */
    uint32_t generation;         /* Coincide con VgcUsbStateFile::generation */
    uint32_t file_count;         /* Numero de entradas VgcUsbFileEntry que siguen a esta cabecera (<= 256) */
} VgcUsbExtFilesHeader;

#pragma pack(pop)

static inline const char *vgcUsbFsTypeToString(uint8_t fs_type) {
    switch (fs_type) {
        case VGC_USB_FS_EXFAT:       return "exFAT";
        case VGC_USB_FS_NTFS:        return "NTFS";
        case VGC_USB_FS_FAT32:       return "FAT32";
        case VGC_USB_FS_FAT12_16:    return "FAT16/12";
        case VGC_USB_FS_UNSUPPORTED: return "Otro";
        default:                     return "Ninguno";
    }
}

#ifdef __cplusplus
}
#endif

#endif /* VGC_USB_STATE_H */
