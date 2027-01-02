#pragma once
#include <stratosphere.hpp>
#include <stratosphere/fssrv/fssrv_interface_adapters.hpp>
#include "fsmitm_usb.hpp"

namespace ams::mitm::fs::vgc {

    constexpr u32 VirtualGameCardHandle     = 0x56474301;
    constexpr u32 VirtualGameCardHandleMask = 0xFFFF0000u;
    constexpr u32 VirtualGameCardHandleTag  = 0x56470000u;

    struct MountedState {
        u32 magic;                 /* 'VGCM' (0x5647434D) */
        u32 virtual_handle;        /* Handle monotonico por montaje: 0x56474301, 0x56474302, ... */
        u64 secure_offset;         /* Offset absoluto en bytes */
        u64 secure_size;           /* Tamaño en bytes */
        u64 title_id;              /* Title ID */
        char xci_path[512];        /* Ruta en la microSD */
    };

    inline bool IsVgcHandleTag(u32 handle) {
        return (handle & VirtualGameCardHandleMask) == VirtualGameCardHandleTag && (handle & 0xFFFFu) != 0;
    }

    inline u32 GetActiveVirtualHandle(const MountedState &state) {
        return IsVgcHandleTag(state.virtual_handle) ? state.virtual_handle : VirtualGameCardHandle;
    }

    /* IDeviceOperator::GetGameCardUpdatePartitionInfo (cmd 203) output. */
    struct GameCardUpdatePartitionInfo {
        u32 cup_version;
        u32 reserved;
        u64 cup_id;
    };
    static_assert(sizeof(GameCardUpdatePartitionInfo) == 0x10);

    /* RightsId alineado a 8 bytes para coincidir con el layout CMIF de cmd 610 (key_gen en +0, rights_id en +8). */
    struct AlignedRightsId {
        u64 low;
        u64 high;
    };
    static_assert(sizeof(AlignedRightsId) == 0x10 && alignof(AlignedRightsId) == 8);

    bool IsVirtualGameCardMounted();
    bool IsVirtualGameCardActiveFast();
    bool IsVgcEjectPending();
    void SyncActiveVirtualHandle(u32 handle);
    void InvalidateMountedStateCache();
    void NotifyVgcStateChanged();
    void ClearRamMountedStateFromUsbDrop();
    void NotifyGameCardFileSystemClosed(u64 client_pid, u32 bound_handle, u32 partition);
    bool GetVirtualMountedState(MountedState *out_state);

    /* Canal de control en RAM @VgcCtrl:/ (0 E/S microSD) y sondeador directo @VgcProbe:/ (sin copia temporal a SD). */
    bool IsVgcCtrlPath(const char *path);
    bool TryHandleVgcCtrlPath(const char *path, u64 program_id, Result *out_rc);
    Result OpenVgcCtrlFileSystem(const char *path, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs);
    bool IsVgcProbePath(const char *path);
    Result OpenVgcProbeNcaFileSystem(const char *probe_path, u32 file_system_proxy_type, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs);
    Result GetVgcProbeProgramId(const char *probe_path, u64 *out_program_id);

    /* Seguimiento de programas lanzados desde almacenamiento instalado (SD/NAND) para evitar colision con XCI montado. */
    void MarkProgramLaunchedNonVgc(u64 program_id);
    void ClearProgramLaunchedNonVgc(u64 program_id);
    bool IsProgramLaunchedNonVgc(u64 program_id);

    /* Composicion hibrida: Base NCA en XCI virtual + Patch NCA instalado en SD (@SdCardContent:/...). */
    Result TryOpenExternalPatchFileSystemForMountedXci(const char *sd_content_path, u64 program_id, u32 file_system_proxy_type, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs);

    /* Sistema de archivos HFS0 tolerante para OpenGameCardFileSystem (soporta splits, trim y hashes HFS0 modificados). */
    Result OpenGameCardHfs0FileSystem(const char *xci_path, u64 base_offset, u64 part_size, u32 active_handle, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs);

    /* Busca una particion (update/normal/secure/logo) en el HFS0 raiz del XCI. */
    bool FindXciPartition(const char *xci_path, const char *name, u64 *out_offset, u64 *out_size);

    /* Busca un archivo (.nca / .cnmt.nca) dentro de una particion HFS0 del XCI. */
    bool FindFileInHfs0Partition(const char *xci_path, u64 partition_offset, const char *file_name, u64 *out_offset, u64 *out_size);

    /* Motor NCA nativo VGC (via ams::fssystem + spl:fs) para montar/leer NCAs de @Gc*:/ o @Sdcard:/atmosphere/vgc_cache/ sin bloqueo DistributionType::GameCard. */
    bool IsVgcNcaInterceptPath(const char *path);
    bool FindNcaInMountedXci(u64 target_program_id, fssystem::NcaHeader::ContentType target_ct, char *out_gc_path, size_t out_size);
    bool FindAnyNcaInMountedXci(u64 target_id, char *out_gc_path, size_t out_size);
    bool FindNcaInMountedXciByProxyType(u64 target_program_id, u32 file_system_proxy_type, char *out_gc_path, size_t out_size);
    bool FindProgramNcaPairInMountedXci(u64 target_program_id, char *out_base_path, size_t base_size, char *out_patch_path, size_t patch_size);
    bool FindManualNcaPairInMountedXci(u64 target_program_id, char *out_base_path, size_t base_size, char *out_patch_path, size_t patch_size);
    Result OpenVirtualNcaReader(const char *path, std::shared_ptr<fssystem::NcaReader> *out_reader);
    Result OpenVirtualNcaFileSystem(const char *path, u32 file_system_proxy_type, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs);
    Result OpenVirtualNcaDataStorage(const char *path, u32 file_system_proxy_type, std::shared_ptr<ams::fs::IStorage> *out_storage);
    Result OpenVirtualNcaFileSystemWithOptionalPatch(const char *base_path, const char *patch_path, u32 file_system_proxy_type, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs);
    Result OpenVirtualNcaDataStorageWithOptionalPatch(const char *base_path, const char *patch_path, u32 file_system_proxy_type, std::shared_ptr<ams::fs::IStorage> *out_storage);
    bool HasResolvedTitleKeyForRightsId(const u8 *rights_id_16);

    /* Adaptador IStorage -> IStorageForBatchRead para cmd 213 en FW 23.0.1+. */
    class VgcBatchReadStorageAdapter : public ams::fs::IStorageForBatchRead {
        private:
            std::shared_ptr<ams::fs::IStorage> m_storage;
        public:
            explicit VgcBatchReadStorageAdapter(std::shared_ptr<ams::fs::IStorage> storage) : m_storage(std::move(storage)) {}
            virtual ~VgcBatchReadStorageAdapter() override = default;

            virtual Result Read(s64 offset, void *buffer, size_t size) override {
                R_RETURN(m_storage->Read(offset, buffer, size));
            }
            virtual Result Write(s64 offset, const void *buffer, size_t size) override {
                AMS_UNUSED(offset, buffer, size);
                R_THROW(ams::fs::ResultUnsupportedOperation());
            }
            virtual Result Flush() override {
                R_RETURN(m_storage->Flush());
            }
            virtual Result SetSize(s64 size) override {
                AMS_UNUSED(size);
                R_THROW(ams::fs::ResultUnsupportedOperation());
            }
            virtual Result GetSize(s64 *out_size) override {
                R_RETURN(m_storage->GetSize(out_size));
            }
            virtual Result OperateRange(void *dst, size_t dst_size, ams::fs::OperationId op_id, s64 offset, s64 size, const void *src, size_t src_size) override {
                R_RETURN(m_storage->OperateRange(dst, dst_size, op_id, offset, size, src, src_size));
            }
            virtual Result BatchRead(void *out0, void *out1, void *out2, void *out3, void *out4, void *out5, void *out6, const void *in) override {
                AMS_UNUSED(out0, out1, out2, out3, out4, out5, out6, in);
                /* Nota: StorageInterfaceAdapterForBatchRead::BatchRead despacha directamente los buffers con sus tamanos a Read(). */
                R_THROW(ams::fs::ResultUnsupportedOperation());
            }
    };

    /* Lee bytes crudos del XCI en la microSD (soporta archivo unico, splits .xc0/.xc1 y carpetas Archive 00/01) o USB. */
    bool ReadXciBytes(const char *xci_path, u64 offset, void *dst, size_t size);

    /* Log a sdmc:/atmosphere/logs/vgc_debug.log (con rotacion automatica de 2 MB). */
    void VgcLog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

    /* Telemetria de arranque: registra programas consultados en FsMitmService::ShouldMitm y los vuelca al montar. */
    void RecordShouldMitmQuery(u64 program_id, bool allowed);
    void DumpShouldMitmQueries();

    struct SplitSdFileImpl;

    class VirtualGameCardStorage : public ams::fs::IStorage {
        private:
            std::shared_ptr<SplitSdFileImpl> m_sd_split;
            bool m_is_open;
            bool m_is_usb;
            std::shared_ptr<const usb::UsbOpenFile> m_usb_file;
            char m_path[512];
            u64 m_base_offset;
            u64 m_size;
            u32 m_bound_handle;
            std::atomic<u32> m_err_log_count{0};
            os::SdkMutex m_io_lock;
        public:
            VirtualGameCardStorage(const char *path, u64 base_offset, u64 size, u32 bound_handle = 0);
            virtual ~VirtualGameCardStorage() override;

            virtual Result Read(s64 offset, void *buffer, size_t size) override;
            virtual Result GetSize(s64 *out_size) override;
            virtual Result Flush() override;
            virtual Result SetSize(s64 size) override;
            virtual Result Write(s64 offset, const void *buffer, size_t size) override;
            virtual Result OperateRange(void *dst, size_t dst_size, ams::fs::OperationId op_id, s64 offset, s64 size, const void *src, size_t src_size) override;
    };

}

/*
 * Interfaz MITM del IDeviceOperator virtual.
 *
 * IMPORTANTE: se declaran todos los comandos de GameCard (rango 200..220) utilizados por Horizon OS 23.0.1.
 * Al ser una interfaz MITM (AMS_SF_DEFINE_MITM_INTERFACE), cualquier otro comando (SD, MMC, etc.)
 * NO produce UnknownCommandId ni cierra la sesion: libstratosphere lo reenvia al IDeviceOperator real.
 */
#define AMS_VGC_I_DEVICE_OPERATOR_INTERFACE_INFO(C, H)                                                                                                                                                                              \
    AMS_SF_METHOD_INFO(C, H, 200, Result, IsGameCardInserted,             (ams::sf::Out<bool> out),                                                                                  (out))                                    \
    AMS_SF_METHOD_INFO(C, H, 202, Result, GetGameCardHandle,              (ams::sf::Out<u32> out),                                                                                   (out))                                    \
    AMS_SF_METHOD_INFO(C, H, 203, Result, GetGameCardUpdatePartitionInfo, (ams::sf::Out<ams::mitm::fs::vgc::GameCardUpdatePartitionInfo> out, u32 handle),                           (out, handle))                            \
    AMS_SF_METHOD_INFO(C, H, 205, Result, GetGameCardAttribute,           (ams::sf::Out<u8> out, u32 handle),                                                                        (out, handle))                            \
    AMS_SF_METHOD_INFO(C, H, 206, Result, GetGameCardDeviceCertificate,   (ams::sf::OutBuffer out, ams::sf::Out<s64> out_size, u32 handle, s64 size),                                (out, out_size, handle, size))            \
    AMS_SF_METHOD_INFO(C, H, 207, Result, GetGameCardAsicInfo,            (ams::sf::OutBuffer out, ams::sf::InBuffer in, s64 out_size, s64 in_size),                                 (out, in, out_size, in_size))             \
    AMS_SF_METHOD_INFO(C, H, 208, Result, GetGameCardIdSet,               (ams::sf::OutBuffer out, s64 size),                                                                        (out, size))                              \
    AMS_SF_METHOD_INFO(C, H, 211, Result, GetGameCardImageHash,           (ams::sf::OutBuffer out, u32 handle, s64 size),                                                            (out, handle, size))                      \
    AMS_SF_METHOD_INFO(C, H, 212, Result, GetGameCardDeviceIdForProdCard, (ams::sf::OutBuffer out, ams::sf::InBuffer in, s64 out_size, s64 in_size),                                 (out, in, out_size, in_size))             \
    AMS_SF_METHOD_INFO(C, H, 217, Result, GetGameCardErrorReportInfo,     (ams::sf::Out<ams::fs::GameCardErrorReportInfo> out),                                                      (out))                                    \
    AMS_SF_METHOD_INFO(C, H, 218, Result, GetGameCardDeviceId,            (ams::sf::OutBuffer out, s64 size),                                                                        (out, size))                              \
    AMS_SF_METHOD_INFO(C, H, 219, Result, ChallengeCardExistence,         (ams::sf::OutBuffer out, ams::sf::InBuffer seed, ams::sf::InBuffer value, u32 handle),                     (out, seed, value, handle))               \
    AMS_SF_METHOD_INFO(C, H, 220, Result, GetGameCardCompatibilityType,   (ams::sf::Out<u8> out, u32 handle),                                                                        (out, handle))                            \
    AMS_SF_METHOD_INFO(C, H, 221, Result, GetGameCardAsicCertificate,     (ams::sf::OutBuffer out, s64 size),                                                                        (out, size))                              \
    AMS_SF_METHOD_INFO(C, H, 222, Result, GetGameCardCardHeader,          (ams::sf::OutBuffer out, s64 size, u32 handle),                                                            (out, size, handle))                      \
    AMS_SF_METHOD_INFO(C, H, 223, Result, SetGameCardSessionCreationDelay,(bool a, bool b, u32 delay),                                                                               (a, b, delay))                            \
    AMS_SF_METHOD_INFO(C, H, 224, Result, GetGameCardApplicationIdList,   (ams::sf::Out<u16> out_count, ams::sf::OutBuffer out, s64 size, u32 handle),                               (out_count, out, size, handle))           \
    AMS_SF_METHOD_INFO(C, H, 225, Result, RegisterGameCardConfigurationData,(ams::sf::InBuffer in, s64 size),                                                                        (in, size))

AMS_SF_DEFINE_MITM_INTERFACE(ams::mitm::fs::vgc, IVgcDeviceOperator, AMS_VGC_I_DEVICE_OPERATOR_INTERFACE_INFO, 0x56474300)

namespace ams::mitm::fs::vgc {

    class VirtualDeviceOperator {
        private:
            FsDeviceOperator m_forward_operator;
        public:
            explicit VirtualDeviceOperator(FsDeviceOperator forward_operator) : m_forward_operator(forward_operator) {}
            ~VirtualDeviceOperator() {
                /* Cierra el objeto remoto asociado a nuestro DomainObjectId (requerido por MITM para no desincronizar el dominio). */
                fsDeviceOperatorClose(&m_forward_operator);
            }

            Result IsGameCardInserted(ams::sf::Out<bool> out);
            Result GetGameCardHandle(ams::sf::Out<u32> out);
            Result GetGameCardUpdatePartitionInfo(ams::sf::Out<GameCardUpdatePartitionInfo> out, u32 handle);
            Result GetGameCardAttribute(ams::sf::Out<u8> out, u32 handle);
            Result GetGameCardDeviceCertificate(ams::sf::OutBuffer out, ams::sf::Out<s64> out_size, u32 handle, s64 size);
            Result GetGameCardAsicInfo(ams::sf::OutBuffer out, ams::sf::InBuffer in, s64 out_size, s64 in_size);
            Result GetGameCardIdSet(ams::sf::OutBuffer out, s64 size);
            Result GetGameCardImageHash(ams::sf::OutBuffer out, u32 handle, s64 size);
            Result GetGameCardDeviceIdForProdCard(ams::sf::OutBuffer out, ams::sf::InBuffer in, s64 out_size, s64 in_size);
            Result GetGameCardErrorReportInfo(ams::sf::Out<ams::fs::GameCardErrorReportInfo> out);
            Result GetGameCardDeviceId(ams::sf::OutBuffer out, s64 size);
            Result ChallengeCardExistence(ams::sf::OutBuffer out, ams::sf::InBuffer seed, ams::sf::InBuffer value, u32 handle);
            Result GetGameCardCompatibilityType(ams::sf::Out<u8> out, u32 handle);
            Result GetGameCardAsicCertificate(ams::sf::OutBuffer out, s64 size);
            Result GetGameCardCardHeader(ams::sf::OutBuffer out, s64 size, u32 handle);
            Result SetGameCardSessionCreationDelay(bool a, bool b, u32 delay);
            Result GetGameCardApplicationIdList(ams::sf::Out<u16> out_count, ams::sf::OutBuffer out, s64 size, u32 handle);
            Result RegisterGameCardConfigurationData(ams::sf::InBuffer in, s64 size);
    };
    static_assert(IsIVgcDeviceOperator<VirtualDeviceOperator>);

    /* Notificador virtual de insercion/extraccion de GameCard (fsp-srv cmd 501).
     * Dispara un os::SystemEvent interproceso tanto ante eventos fisicos reales como al cambiar vgc_mounted.bin. */
    class VirtualGameCardEventNotifier {
        private:
            FsEventNotifier m_forward_notifier;
            ::Event m_real_event;
            bool m_has_real_event;
            os::SystemEvent m_event;
        public:
            explicit VirtualGameCardEventNotifier(FsEventNotifier forward_notifier);
            ~VirtualGameCardEventNotifier();

            Result GetEventHandle(ams::sf::OutCopyHandle out);

            void SignalVirtualEvent();
            void PollRealEvent();
            void DrainRealEvent();
    };
    static_assert(ams::fssrv::sf::IsIEventNotifier<VirtualGameCardEventNotifier>);

}
