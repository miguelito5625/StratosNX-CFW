#pragma once
#include <stratosphere.hpp>
#include <memory>
#include <string>
#include <vector>

namespace ams::mitm::fs::vgc::usb {

    constexpr u32 UsbStateMagic      = 0x55534256u; /* 'VBSU' */
    constexpr u32 UsbStateVersion    = 1u;
    constexpr size_t MaxUsbVolumes   = 8;
    constexpr size_t MaxUsbFiles     = 64;
    constexpr u32 UsbExtFilesMagic   = 0x32464256u; /* 'VBF2' */
    constexpr u32 UsbExtFilesVersion = 1u;
    constexpr size_t MaxUsbExtFiles  = 256;

    enum UsbFsType : u8 {
        UsbFsType_None        = 0,
        UsbFsType_ExFat       = 1,
        UsbFsType_Ntfs        = 2,
        UsbFsType_Fat32       = 3,
        UsbFsType_Fat12_16    = 4,
        UsbFsType_Unsupported = 5,
    };

    struct FileExtent {
        u64 logical_offset;
        u64 disk_byte_offset; /* UINT64_MAX = sparse (ceros) */
        u64 length;
    };

    struct UsbOpenFile {
        int volume_index;
        u32 volume_generation;
        u64 file_size;
        bool is_resident;
        std::vector<FileExtent> extents;
        std::vector<u8> resident_data;
    };

    /* Inicia el hilo watcher de dispositivos USB Mass Storage (espera a que qlaunch haya arrancado). */
    void NotifyQlaunchReady();
    void StartUsbWatcher();

    /* Comprueba si una ruta corresponde a USB ("usb0:/..." o "@Usb0:/..."). */
    bool IsUsbPath(const char *path);

    /* Fast-path atomico (sin locks): true si hay al menos un volumen USB NTFS/exFAT montado y listo. */
    bool HasUsableVolume();
    /* Fast-path atomico (sin locks): true si hay al menos una carpeta raiz no reservada expuesta en USB. */
    bool HasExposedUsbDirs();
    /* True mientras el subsistema USB esta suspendido por reposo (PSC) o esperando reconexion tras despertar. */
    bool IsUsbSleepSuspended();
    /* True mientras el subsistema USB espera reconexion transparente (reposo PSC o ventana de gracia por micro-corte). */
    bool IsUsbReconnecting();
    /* Secuencia atomica de la ultima notificacion USB publicada (permite sondeo en RAM sin leer SD). */
    u32 GetLatestUsbNotifySeq();

    /* Consultas rapidas en RAM del indice de carpetas raiz no reservadas presentes en USB (ej. "switch", "gta3", "roms"). */
    bool IsUsbReservedRootDir(const char *top_dir_name);
    bool IsUsbExposedRootDir(const char *top_dir_name);
    void GetUsbExposedRootDirs(std::vector<std::string> &out_names);
    bool IsUsbSwitchExcludedChild(const char *child_name);

    /* Operaciones de overlay transparente (solo lectura desde USB, resiliente a Sleep/Wake, soporte exFAT + NTFS completo). */
    bool UsbOverlayGetEntryType(const char *sd_path, ams::fs::DirectoryEntryType *out_type);
    bool UsbOverlayGetFileSize(const char *sd_path, u64 *out_size);
    Result UsbOverlayOpenFileReadOnly(const char *sd_path, std::unique_ptr<ams::fs::fsa::IFile> *out_file);
    Result UsbOverlayReadDir(const char *sd_path, ams::fs::OpenDirectoryMode mode, std::vector<ams::fs::DirectoryEntry> &out_entries);

    /* Abre un archivo en un volumen USB NTFS/exFAT montado y obtiene su tabla de extents. */
    bool OpenUsbFile(const char *path, UsbOpenFile *out_file);

    /* Abre un archivo USB usando cache compartida de extents (O(1) sin re-recorrer FAT/MFT ni copiar vectores). */
    std::shared_ptr<const UsbOpenFile> OpenUsbFileCached(const char *path);

    /* Lee bytes desde un UsbOpenFile ya abierto (con cache de bloques y proteccion de desconexion). */
    Result ReadUsbFile(const UsbOpenFile &file, u64 offset, void *dst, size_t size, size_t *out_read = nullptr);

    /* Helper directo para ReadXciBytes / HFS0 (usa cache de archivos USB abiertos). */
    bool ReadUsbPathBytes(const char *path, u64 offset, void *dst, size_t size);

    /* Crea un ams::fs::IStorage respaldado directamente por un archivo USB (para VGC y cmd 206 @Usb*:). */
    Result OpenUsbFileStorage(const char *path, u64 base_offset, u64 sub_size, std::shared_ptr<ams::fs::IStorage> *out_storage);

    /* Abre un volumen USB (ej. "@Usb0:/") como ams::fs::fsa::IFileSystem (exFAT R/W, NTFS R/O). */
    Result OpenUsbVolumeFileSystem(const char *path, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs);

}
