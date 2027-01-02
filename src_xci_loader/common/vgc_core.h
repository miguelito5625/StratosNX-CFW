#ifndef VGC_CORE_H
#define VGC_CORE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define VGC_XCI_MAGIC               0x44414548 /* "HEAD" in Little-Endian */
#define VGC_HFS0_MAGIC              0x30534648 /* "HFS0" in Little-Endian */
#define VGC_NCA3_MAGIC              0x3341434E /* "NCA3" in Little-Endian */

#define VGC_SECTOR_SIZE             512
#define VGC_MAX_SPLIT_FILES         16
#define VGC_MAX_PATH_LEN            512
#define VGC_MAX_PARTITIONS          8
#define VGC_MAX_SECURE_FILES        512
#define VGC_MAX_SECURE_STRTAB       32768

/* Códigos de error VGC */
typedef enum {
    VGC_OK                      =  0,
    VGC_ERR_INVALID_ARG         = -1,
    VGC_ERR_FILE_NOT_FOUND      = -2,
    VGC_ERR_IO                  = -3,
    VGC_ERR_INVALID_MAGIC       = -4,
    VGC_ERR_PARTITION_NOT_FOUND = -5,
    VGC_ERR_OUT_OF_BOUNDS       = -6,
    VGC_ERR_PARSE_FAILED        = -7,
    VGC_ERR_NO_MEMORY           = -8
} VgcResult;

/* Particiones estándar en el Root HFS0 de un XCI */
typedef enum {
    VGC_PARTITION_UPDATE = 0,
    VGC_PARTITION_NORMAL = 1,
    VGC_PARTITION_SECURE = 2,
    VGC_PARTITION_LOGO   = 3,
    VGC_PARTITION_UNKNOWN = 0xFF
} VgcPartitionType;

#pragma pack(push, 1)

/* Cabecera XCI ("HEAD") en offset 0x100 */
typedef struct {
    uint8_t  signature[0x100];      /* 0x000 - 0x0FF: Firma RSA */
    uint32_t magic;                 /* 0x100 - 0x103: "HEAD" (0x44414548) */
    uint32_t secure_area_block;     /* 0x104 - 0x107: Offset área segura en bloques de 512B */
    uint32_t backup_area_block;     /* 0x108 - 0x10B: Offset área backup */
    uint8_t  title_kek_index;       /* 0x10C: Indices de TitleKey/KEK */
    uint8_t  card_size_id;          /* 0x10D: 0xFA=1GB, 0xF8=2GB, 0xF0=4GB, 0xE0=8GB, 0xE1=16GB, 0xE2=32GB */
    uint8_t  header_version;        /* 0x10E: Version/variante de cabecera */
    uint8_t  flags;                 /* 0x10F: Flags */
    uint64_t package_id;            /* 0x110 - 0x117: Package ID (8 bytes) */
    uint32_t valid_data_end_block;  /* 0x118 - 0x11B: ValidDataEndAddress (unidades de 0x200 bytes) */
    uint32_t reserved_or_t2;        /* 0x11C - 0x11F: Reservado / variante T2 */
    uint8_t  reversed_iv[16];       /* 0x120 - 0x12F */
    uint64_t root_hfs0_offset;      /* 0x130 - 0x137: Offset Root HFS0 (usualmente 0xF000 o 0x10000) */
    uint64_t root_hfs0_size;        /* 0x138 - 0x13F: Tamaño cabecera Root HFS0 */
    uint8_t  root_hfs0_hash[32];    /* 0x140 - 0x15F: Hash SHA256 Root HFS0 */
    uint8_t  initial_data_hash[32]; /* 0x160 - 0x17F */
    uint8_t  card_parameters[128];  /* 0x180 - 0x1FF */
} VgcXciHeader;

/* Cabecera HFS0 (16 bytes) */
typedef struct {
    uint32_t magic;                 /* "HFS0" */
    uint32_t num_files;             /* Número de archivos/particiones */
    uint32_t string_table_size;     /* Tamaño tabla de nombres */
    uint32_t reserved;              /* Relleno */
} VgcHfs0Header;

/* Entrada de archivo en tabla HFS0 (64 bytes) */
typedef struct {
    uint64_t data_offset;           /* Offset relativo al final de la tabla de cadenas */
    uint64_t data_size;             /* Tamaño del archivo */
    uint32_t string_table_offset;   /* Offset del nombre en el string table */
    uint32_t hashed_size;           /* Tamaño a validar con hash */
    uint64_t reserved;
    uint8_t  sha256[32];            /* Hash SHA256 */
} VgcHfs0FileEntry;

#pragma pack(pop)

/* Metadatos extraídos de un archivo dentro de una partición */
typedef struct {
    char name[128];
    uint64_t offset;                /* Offset absoluto dentro de la imagen XCI */
    uint64_t size;
} VgcFileEntryInfo;

/* Partición parseada */
typedef struct {
    char name[32];
    VgcPartitionType type;
    uint64_t start_offset;          /* Offset absoluto en bytes dentro del XCI */
    uint64_t size;
    uint32_t num_files;
    VgcFileEntryInfo *files;        /* Asignado dinamicamente en heap solo para secure (soporta 512+ archivos sin inflar stack) */
} VgcPartitionInfo;

/* Estructura para soporte de división de archivos FAT32 (.xc0, .xc1, etc.) */
typedef struct {
    char path[VGC_MAX_PATH_LEN];
    uint64_t size;
    uint64_t cumulative_offset;
} VgcSplitPart;

/* Contexto principal de un XCI montado */
typedef struct {
    char base_path[VGC_MAX_PATH_LEN];
    bool is_usb;
#ifdef __SWITCH__
    FsStorage usb_storage;
#endif
    bool is_split;
    bool is_split_dir;
    uint32_t split_count;
    VgcSplitPart split_parts[VGC_MAX_SPLIT_FILES];
    uint64_t total_xci_size;
    uint64_t xci_base_offset;       /* 0 para XCI estandar ("HEAD" en 0x100), 0x1000 para XCI con Key Area ("HEAD" en 0x1100) */

    /* Handle de lectura persistente para evitar fopen/fclose en cada lectura */
    FILE    *open_fp;
    int32_t  open_part_idx;

    VgcXciHeader header;

    uint32_t partition_count;
    VgcPartitionInfo partitions[VGC_MAX_PARTITIONS];

    /* Partición Secure en caché */
    bool has_secure_partition;
    uint32_t secure_partition_idx;

    /* Handle simulado de cartucho */
    uint32_t virtual_handle;
    bool is_mounted;
} VgcContext;

/* Metadatos de juego extraídos */
typedef struct {
    char title_name[256];
    char publisher[128];
    char version[32];
    uint64_t package_id;            /* PackageId real de cabecera XCI (8 bytes, 0x110) */
    uint64_t title_id;              /* Identificador derivado de CNMT si esta disponible, o package_id como respaldo */
    uint64_t total_size;
    uint32_t partition_count;
    uint32_t nca_count;
    uint8_t  rom_size_code;
    bool     has_cnmt_nca;
} VgcGameMetadata;

/* Decodifica el codigo RomSize de la cabecera XCI (0xFA..0xE2) */
const char* vgcCardSizeIdToString(uint8_t card_size_id);

/* Comprueba si la ruta corresponde a un volumen USB (usb0:/... o @Usb0:/...) */
bool vgcIsUsbPath(const char *path);

/* Funciones del API del Núcleo VGC */
VgcResult vgcOpen(VgcContext *ctx, const char *path);
void      vgcClose(VgcContext *ctx);

/* Lectura de bloques a bajo nivel con traducción transparente de splits FAT32 */
VgcResult vgcReadAbsoluteBytes(const VgcContext *ctx, uint64_t abs_offset, void *buffer, size_t size);

/* Lectura por partición (offset relativo al inicio de la partición) */
VgcResult vgcReadPartitionBytes(const VgcContext *ctx, VgcPartitionType partition, uint64_t offset, void *buffer, size_t size);

/* Información de particiones */
VgcResult vgcGetPartitionInfo(const VgcContext *ctx, VgcPartitionType partition, uint64_t *out_base_offset, uint64_t *out_size);

/* Extracción de metadatos oficiales (nombre, desarrollador, Title ID) */
VgcResult vgcExtractMetadata(const VgcContext *ctx, VgcGameMetadata *out_meta);

/* Calcula una clave unica de 64 bits derivada del contenido XCI (evita colisiones en Super-XCIs con package_id repetido) */
uint64_t  vgcComputeContentCacheKey(const VgcContext *ctx);

/* Comprueba si un directorio corresponde a un XCI dividido por carpeta (00, 01, ...) */
bool      vgcIsSplitDirectory(const char *path);

#ifdef __cplusplus
}
#endif

#endif /* VGC_CORE_H */
