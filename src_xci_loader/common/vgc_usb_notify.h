#ifndef VGC_USB_NOTIFY_H
#define VGC_USB_NOTIFY_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VGC_USB_NOTIFY_PATH     "sdmc:/atmosphere/vgc_usb_notify.bin"
#define VGC_USB_NOTIFY_MAGIC    0x5553424Eu /* 'NBSU' */
#define VGC_USB_NOTIFY_VERSION  1u
#define VGC_USB_NOTIFY_RING     8u

typedef enum {
    VGC_USB_NOTIFY_NONE           = 0,
    VGC_USB_NOTIFY_CONNECTED_OK   = 1, /* exFAT o NTFS montado y accesible */
    VGC_USB_NOTIFY_UNSUPPORTED_FS = 2, /* FAT32, FAT16/12, ext4, HFS+, APFS u otro no compatible */
    VGC_USB_NOTIFY_ACCESS_ERROR   = 3, /* exFAT o NTFS detectado pero inaccesible / corrupto */
    VGC_USB_NOTIFY_DISCONNECTED   = 4  /* Dispositivo USB desconectado */
} VgcUsbNotifyEventType;

#pragma pack(push, 1)

typedef struct {
    uint32_t seq;               /* Secuencia monotonica >= 1 (0 = ranura vacia) */
    uint32_t event_type;        /* VgcUsbNotifyEventType */
    int32_t  device_if_id;      /* ID de interfaz usb:hs */
    uint8_t  fs_type;           /* VgcUsbFsType */
    uint8_t  space_valid;       /* 1 si total/used/free son validos */
    uint8_t  pad[2];
    uint64_t total_bytes;       /* Espacio total del volumen en bytes */
    uint64_t used_bytes;        /* Espacio utilizado en bytes */
    uint64_t free_bytes;        /* Espacio libre en bytes */
    char     device_name[64];   /* Etiqueta de volumen o fabricante/producto */
    char     fs_name[24];       /* "exFAT", "NTFS", "FAT32", "FAT16", "ext4", "HFS+", "APFS", etc. */
} VgcUsbNotifyEvent;

typedef struct {
    uint32_t magic;             /* VGC_USB_NOTIFY_MAGIC */
    uint32_t version;           /* VGC_USB_NOTIFY_VERSION */
    uint32_t latest_seq;        /* Ultima secuencia publicada */
    uint32_t count;             /* Cantidad de eventos en ring (<= VGC_USB_NOTIFY_RING) */
    VgcUsbNotifyEvent events[VGC_USB_NOTIFY_RING];
} VgcUsbNotifyFile;

#pragma pack(pop)

/* Formatea bytes a cadena GB legible (ej. "465.8 GB" o "3.73 GB" si < 10 GB) */
static inline void vgcUsbFormatGb(uint64_t bytes, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    const double gb = (double)bytes / (1024.0 * 1024.0 * 1024.0);
    if (gb < 10.0) {
        snprintf(out, out_sz, "%.2f GB", gb);
    } else if (gb < 1000.0) {
        snprintf(out, out_sz, "%.1f GB", gb);
    } else {
        snprintf(out, out_sz, "%.0f GB", gb);
    }
}

#ifdef __cplusplus
}
#endif

#endif /* VGC_USB_NOTIFY_H */
