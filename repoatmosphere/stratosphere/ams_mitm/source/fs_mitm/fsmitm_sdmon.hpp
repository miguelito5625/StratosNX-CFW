#pragma once
#include <stratosphere.hpp>
#include <memory>

namespace ams::mitm::fs::sdmon {

    constexpr u32    SdMonMagic    = 0x4E4D4453u; /* 'SDMN' */
    constexpr u32    SdMonVersion  = 1u;
    constexpr size_t MaxProcsOut   = 32;

    enum OpKind : u8 {
        OpKind_None    = 0,
        OpKind_Mount   = 1,
        OpKind_Open    = 2,
        OpKind_Read    = 3,
        OpKind_Write   = 4,
        OpKind_OpenDir = 5,
        OpKind_Stat    = 6,
        OpKind_Commit  = 7,
        OpKind_Create  = 8,
        OpKind_Delete  = 9,
        OpKind_Rename  = 10,
    };

    constexpr u8 Flag_UsbOverlay    = (1u << 0);
    constexpr u8 Flag_DeepMonitored = (1u << 1);
    constexpr u8 Flag_QueueLimited  = (1u << 2);

    /* Limites de la cola priorizada de concurrencia microSD en fs.mitm:
     * - MaxConcurrentSdOps:    maximo 2 operaciones SD de apps/homebrew simultaneas en fsp-srv.
     * - MaxConcurrentSdWrites: maximo 1 escritura/commit/mutacion exFAT simultanea.
     * - MaxQueuedWaiters:      maximo 8 hilos en espera (sobre 16 hilos fs.mitm -> >=6 libres para HOS/HOME). */
    constexpr u32 MaxConcurrentSdOps    = 2u;
    constexpr u32 MaxConcurrentSdWrites = 1u;
    constexpr u32 MaxQueuedWaiters      = 8u;

    enum SdPriority : u8 {
        SdPriority_Critical    = 0, /* Horizon OS / Qlaunch / PhotoViewer (QLaunchMod) / Ns / Ncm / Loader / Am */
        SdPriority_Interactive = 1, /* Metadatos ligeros y directorios (Stat, Open, OpenDir, DirRead, FreeSpace) */
        SdPriority_Bulk        = 2, /* Datos y mutaciones (Read, Write, Flush, Commit, Create, Delete, Rename) */
    };

    #pragma pack(push, 1)
    struct ProcEntryWire {
        u64  program_id;
        u32  active_fsp_sessions;
        u32  active_sd_handles;
        u32  in_flight_ops;
        u32  ops_per_sec;
        u64  total_ops;
        u64  total_sd_mounts;
        u64  read_bytes;
        u64  write_bytes;
        u64  last_tick;
        u8   last_op;
        u8   flags;
        u8   pad[6];
        char last_path[48];
    };
    static_assert(sizeof(ProcEntryWire) == 120);

    struct SnapshotWire {
        u32 magic;
        u32 version;
        u64 snapshot_tick;
        u32 deep_trace_enabled;
        u32 usb_notify_seq;
        u32 total_fsp_sessions;
        u32 total_sd_handles;
        u32 total_in_flight;
        u32 total_ops_per_sec;
        u32 active_proc_count;
        u32 entry_count;
        ProcEntryWire entries[MaxProcsOut];
    };
    static_assert(sizeof(SnapshotWire) == 48 + MaxProcsOut * 120);
    #pragma pack(pop)

    /* Inicializa la comprobacion diferida de /stratosnx_sdmon.flag (solo una vez tras arranque de qlaunch). */
    void NotifyQlaunchReady();
    bool IsDeepTraceEnabled();
    void SetDeepTraceEnabled(bool enabled);
    void ResetCounters();

    /* Seguimiento de sesiones fsp-srv activas por program_id. */
    void OnFspSessionOpen(u64 program_id);
    void OnFspSessionClose(u64 program_id);

    class ScopedFspSession final {
        private:
            u64 m_program_id;
        public:
            explicit ScopedFspSession(u64 program_id) : m_program_id(program_id) {
                OnFspSessionOpen(m_program_id);
            }
            ~ScopedFspSession() {
                OnFspSessionClose(m_program_id);
            }
            ScopedFspSession(const ScopedFspSession &) = delete;
            ScopedFspSession &operator=(const ScopedFspSession &) = delete;
    };

    /* Registro ligero de montaje SD y operaciones internas de ams_mitm (0 E/S microSD). */
    void RecordSdMount(u64 program_id, bool usb_overlay, bool deep_monitored);
    void RecordSdHandleOpen(u64 program_id, bool usb_overlay, bool deep_monitored);
    void RecordSdHandleClose(u64 program_id);
    void RecordInternalSdOp(OpKind op, const char *path, u64 read_bytes = 0, u64 write_bytes = 0);

    /* Envuelve un IFileSystem para contabilizar handles activos, limitar concurrencia en cola FIFO,
     * medir in_flight, ops/s y ultima ruta en RAM. Mantiene viva fwd_keepalive hasta cerrar el FS. */
    std::shared_ptr<ams::fs::fsa::IFileSystem> CreateMonitoredFileSystem(
        std::shared_ptr<ams::fs::fsa::IFileSystem> base,
        u64 program_id,
        bool usb_overlay,
        bool deep_monitored,
        bool enforce_queue_limit = true,
        std::shared_ptr<::Service> fwd_keepalive = nullptr);

    /* Ventana de prioridad HOME: no bloqueante (0 ms), activa/desactiva en RAM la prioridad
     * para QLaunchMod (auto-expira tras 3 s por seguridad) y rastrea en RAM el marcador
     * /config/SwitchU/stratos_close_on_home.pid para 0 E/S SD en HOME. */
    void BeginHomePriority(u64 running_tid = 0);
    void EndHomePriority();
    bool IsHomePriorityActive();
    void PollHomePriorityStallDiag();
    void SetVirtualDomainCounters(const std::atomic<u32> *vgc_active, const std::atomic<u32> *sdq_active);
    bool IsStratosMarkerActiveForTid(u64 program_id);
    void ClearStratosMarker();

    /* Atiende rutas de control rapidas sin asignar VFS ni DomainObjectId ("@SdMon:home_enter" /
     * "@SdMon:home_exit") devolviendo true si la ruta fue consumida. */
    bool TryHandleControlPath(const char *path, u64 program_id, Result *out_rc);

    /* Atiende rutas virtuales "@SdMon:/", "@SdMon:on", "@SdMon:off", "@SdMon:reset" (0 E/S microSD). */
    bool IsSdMonPath(const char *path);
    Result OpenSdMonFileSystem(const char *path, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs);

}
