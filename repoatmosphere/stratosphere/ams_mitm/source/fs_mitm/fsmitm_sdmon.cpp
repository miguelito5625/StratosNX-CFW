/*
 * fsmitm_sdmon.cpp — Monitor de actividad microSD en tiempo real (100% en RAM, 0 escrituras SD)
 *
 * Contabiliza por program_id:
 *  - Sesiones fsp-srv activas
 *  - Handles OpenSdCardFileSystem activos (cuando pasan por wrapper o traza profunda)
 *  - Operaciones SD en vuelo en este instante (in_flight_ops)
 *  - Operaciones por segundo (ops_per_sec) y bytes leidos/escritos
 *  - Ultima operacion y ruta corta
 *
 * Lectura instantanea sin tocar la microSD abriendo "@SdMon:/" via fsp-srv cmd 10:
 *  - /snapshot.bin (SnapshotWire de 3632 bytes)
 *  - /snapshot.txt (tabla legible para depuracion / UDP netlog)
 * Control en vivo sin reiniciar:
 *  - "@SdMon:on"    -> activa traza profunda (envuelve nuevos OpenSdCardFileSystem excepto qlaunch)
 *  - "@SdMon:off"   -> desactiva traza profunda (bypass total de produccion)
 *  - "@SdMon:reset" -> reinicia contadores acumulados
 */
#include "fsmitm_sdmon.hpp"
#include "fsmitm_usb.hpp"
#include "fsmitm_vgc.hpp"
#include "../amsmitm_fs_utils.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace ams::mitm::fs::sdmon {

    namespace {

        constexpr size_t TableCapacity    = 48;
        constexpr u64    AmsMitmProgramId = 0x010041544D530000ULL;
        constexpr u64    TicksPerSecond   = 19200000ULL;

        struct Slot {
            std::atomic<u64> program_id{0};
            std::atomic<u32> active_fsp_sessions{0};
            std::atomic<u32> active_sd_handles{0};
            std::atomic<u32> in_flight_ops{0};
            std::atomic<u64> total_ops{0};
            std::atomic<u64> total_sd_mounts{0};
            std::atomic<u64> read_bytes{0};
            std::atomic<u64> write_bytes{0};
            std::atomic<u64> last_tick{0};
            std::atomic<u64> cur_sec_bucket{0};
            std::atomic<u32> ops_cur_sec{0};
            std::atomic<u32> ops_prev_sec{0};
            std::atomic<u8>  last_op{0};
            std::atomic<u8>  flags{0};
            std::atomic<u32> path_seq{0};
            char             last_path[48];
        };

        constinit Slot             g_slots[TableCapacity] = {};
        constinit os::SdkMutex     g_alloc_lock;
        constinit std::atomic_bool g_qlaunch_ready{false};
        constinit std::atomic_bool g_flag_checked{false};
        constinit std::atomic_bool g_deep_trace{false};

        /* Cola priorizada de concurrencia microSD (intrusiva en stack, 0 allocaciones heap, imposible
         * de bloquear permanentemente por timeouts o tickets atascados):
         *  - Tier 0 (Critical): Horizon OS, Qlaunch, PhotoViewer (QLaunchMod), Ns, Ncm, Loader, Am,
         *    Settings, Sdb, Glue -> 0 espera, paso directo.
         *  - Tier 1 (Interactive): Stat/Open/OpenDir/DirRead/FreeSpace -> prioridad sobre Bulk con
         *    limite anti-inanicion (MaxInteractiveBurst = 4).
         *  - Tier 2 (Bulk): Read/Write/Flush/Commit/Create/Delete/Rename -> FIFO justo; max 2 ops
         *    concurrentes en vuelo y max 1 escritura/mutacion simultanea en exFAT.
         *  - Ventana HOME (@SdMon:home_enter / @SdMon:home_exit): drena ops activas (<=150 ms) y
         *    pausa nuevas ops de usuario mientras QLaunchMod inicia (auto-expira tras 3.0 s).
         *  - Proteccion de pool (MaxQueuedWaiters = 6 sobre 12 hilos): deja >=4 hilos fs.mitm
         *    siempre disponibles para Horizon OS, daemon y QLaunchMod. */
        constexpr u32 MaxInteractiveBurst   = 4u;
        constexpr u64 HomePriorityMaxNs     = 3'000'000'000ULL;
        constexpr u64 HomeStallDiagNs       = 1'500'000'000ULL;
        constexpr u64 MaxNormalWaitNs       = 2'000'000'000ULL;
        constexpr u64 HomeOverflowHoldMaxNs = 150'000'000ULL;
        constexpr u64 OverflowStepNs        = 50'000'000ULL;
        constexpr u64 NormalOverflowYieldNs = 15'000'000ULL;

        struct WaitNode {
            WaitNode *prev;
            WaitNode *next;
            u8        tier;     /* 0 = Interactive, 1 = Bulk */
            bool      is_write;
            bool      in_list;
        };

        constinit os::SdkMutex              g_sd_queue_lock;
        constinit os::SdkConditionVariable  g_sd_queue_cv;
        constinit u32                       g_sd_queue_active{0};
        constinit u32                       g_sd_queue_active_writes{0};
        constinit WaitNode                 *g_wait_head[2] = { nullptr, nullptr };
        constinit WaitNode                 *g_wait_tail[2] = { nullptr, nullptr };
        constinit u32                       g_wait_count[2] = { 0, 0 };
        constinit u32                       g_interactive_burst{0};

        constinit bool                      g_home_priority_flag{false};
        constinit u64                       g_home_priority_deadline{0};
        constinit u64                       g_home_enter_tick{0};
        constinit u64                       g_home_enter_tid{0};
        constinit bool                      g_home_stall_logged{false};
        constinit std::atomic<bool>         g_home_priority_atomic{false};
        constinit std::atomic<u64>          g_stratos_marker_tid{0};
        constinit std::atomic<const std::atomic<u32> *> g_vgc_dom_active_ptr{nullptr};
        constinit std::atomic<const std::atomic<u32> *> g_sdq_dom_active_ptr{nullptr};

        constinit std::atomic<u32>          g_sd_queue_waiting{0};
        constinit std::atomic<u32>          g_sd_queue_peak_active{0};
        constinit std::atomic<u64>          g_sd_queue_total_throttled{0};
        constinit std::atomic<u64>          g_sd_queue_home_holds{0};
        constinit std::atomic<u64>          g_sd_queue_home_enters{0};
        constinit std::atomic<u64>          g_sd_queue_overflow_bypasses{0};

        bool IsStratosHomeMarkerPath(const char *path) {
            if (!path || path[0] == '\0') return false;
            const char *p = path;
            if (std::strncmp(p, "sdmc:", 5) == 0) p += 5;
            while (*p == '/') p++;
            /* Comparacion insensible a mayusculas para FAT/exFAT: config/SwitchU/stratos_close_on_home.pid */
            static constexpr const char kTarget[] = "config/switchu/stratos_close_on_home.pid";
            for (size_t i = 0; kTarget[i] != '\0'; i++) {
                char c = p[i];
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
                if (c != kTarget[i]) return false;
            }
            return p[sizeof(kTarget) - 1] == '\0';
        }

        u64 NowTicks() {
            return static_cast<u64>(os::GetSystemTick().GetInt64Value());
        }

        u64 NsToTicks(u64 ns) {
            return static_cast<u64>(os::ConvertToTick(TimeSpan::FromNanoSeconds(static_cast<s64>(ns))).GetInt64Value());
        }

        u64 TicksToNs(u64 ticks) {
            return static_cast<u64>(os::Tick(static_cast<s64>(ticks)).ToTimeSpan().GetNanoSeconds());
        }

        bool IsPrioritySystemClient(u64 program_id) {
            return program_id == 0x0100000000001000ULL || /* Qlaunch (HomeNX daemon) */
                   program_id == 0x010000000000100DULL || /* PhotoViewer (HomeNX menu / QLaunchMod) */
                   program_id == 0x0100000000001001ULL || /* MaintenanceMenu */
                   program_id == 0x010000000000001FULL || /* Ns */
                   program_id == 0x0100000000000002ULL || /* Ncm */
                   program_id == 0x0100000000000001ULL || /* Loader */
                   program_id == 0x010000000000001EULL || /* Am */
                   program_id == 0x0100000000000013ULL || /* Settings */
                   program_id == 0x0100000000000012ULL || /* Sdb */
                   program_id == 0x010000000000003BULL;   /* Glue */
        }

        bool RefreshHomePriorityLocked(u64 now_tick) {
            if (!g_home_priority_flag) {
                return false;
            }
            if (now_tick >= g_home_priority_deadline) {
                g_home_priority_flag = false;
                g_home_priority_deadline = 0;
                g_home_priority_atomic.store(false, std::memory_order_release);
                g_sd_queue_cv.Broadcast();
                return false;
            }
            return true;
        }

        void EnqueueWaitNodeLocked(WaitNode *node) {
            const u8 t = node->tier;
            node->prev = g_wait_tail[t];
            node->next = nullptr;
            if (g_wait_tail[t] != nullptr) {
                g_wait_tail[t]->next = node;
            } else {
                g_wait_head[t] = node;
            }
            g_wait_tail[t] = node;
            node->in_list = true;
            g_wait_count[t]++;
            g_sd_queue_waiting.store(g_wait_count[0] + g_wait_count[1], std::memory_order_relaxed);
        }

        void UnlinkWaitNodeLocked(WaitNode *node) {
            if (!node->in_list) {
                return;
            }
            const u8 t = node->tier;
            if (node->prev != nullptr) {
                node->prev->next = node->next;
            } else {
                g_wait_head[t] = node->next;
            }
            if (node->next != nullptr) {
                node->next->prev = node->prev;
            } else {
                g_wait_tail[t] = node->prev;
            }
            node->prev = nullptr;
            node->next = nullptr;
            node->in_list = false;
            if (g_wait_count[t] > 0) {
                g_wait_count[t]--;
            }
            g_sd_queue_waiting.store(g_wait_count[0] + g_wait_count[1], std::memory_order_relaxed);
        }

        WaitNode *FirstEligibleInTierLocked(u8 tier) {
            for (WaitNode *n = g_wait_head[tier]; n != nullptr; n = n->next) {
                if (!n->is_write || g_sd_queue_active_writes < MaxConcurrentSdWrites) {
                    return n;
                }
            }
            return nullptr;
        }

        WaitNode *SelectNextEligibleLocked() {
            if (g_sd_queue_active >= MaxConcurrentSdOps) {
                return nullptr;
            }
            WaitNode *inter = FirstEligibleInTierLocked(0);
            WaitNode *bulk  = FirstEligibleInTierLocked(1);
            if (inter != nullptr && bulk != nullptr) {
                if (g_interactive_burst >= MaxInteractiveBurst) {
                    return bulk;
                }
                return inter;
            }
            return (inter != nullptr) ? inter : bulk;
        }

        void RecordPeakActiveLocked() {
            u32 cur_peak = g_sd_queue_peak_active.load(std::memory_order_relaxed);
            while (g_sd_queue_active > cur_peak &&
                   !g_sd_queue_peak_active.compare_exchange_weak(cur_peak, g_sd_queue_active, std::memory_order_relaxed)) {}
        }

        class ScopedSdQueueSlot final {
            private:
                bool m_acquired;
                bool m_is_write;
            public:
                explicit ScopedSdQueueSlot(u64 program_id, bool enforce_limit,
                                           SdPriority priority = SdPriority_Bulk,
                                           bool is_write = false)
                    : m_acquired(false), m_is_write(is_write)
                {
                    if (!enforce_limit || priority == SdPriority_Critical || IsPrioritySystemClient(program_id)) {
                        return;
                    }
                    const u8 tier = (priority == SdPriority_Interactive) ? 0u : 1u;

                    std::scoped_lock lk(g_sd_queue_lock);
                    u64 now = NowTicks();
                    bool home_prio = RefreshHomePriorityLocked(now);

                    const bool slot_free = !home_prio &&
                                           (g_sd_queue_active < MaxConcurrentSdOps) &&
                                           (!is_write || g_sd_queue_active_writes < MaxConcurrentSdWrites) &&
                                           (SelectNextEligibleLocked() == nullptr);

                    if (!slot_free) {
                        const u32 cur_waiters = g_wait_count[0] + g_wait_count[1];
                        if (cur_waiters >= MaxQueuedWaiters) {
                            /* Proteccion de pool de hilos fs.mitm (16 hilos, max 8 en espera -> >=6 libres
                             * siempre para Horizon OS / daemon / QLaunchMod): durante HOME retiene en
                             * cortes cortos hasta <=400 ms (cubre arranque de QLaunchMod sin saturar fsp-srv);
                             * fuera de HOME cede brevemente para evitar rafagas simultaneas. */
                            if (home_prio) {
                                g_sd_queue_home_holds.fetch_add(1, std::memory_order_relaxed);
                                const u64 hold_end = now + NsToTicks(HomeOverflowHoldMaxNs);
                                while (RefreshHomePriorityLocked(NowTicks())) {
                                    const u64 cur = NowTicks();
                                    if (cur >= hold_end) break;
                                    const u64 rem_ns = std::max<u64>(1'000'000ULL, TicksToNs(hold_end - cur));
                                    const u64 step_ns = std::min<u64>(rem_ns, OverflowStepNs);
                                    g_sd_queue_cv.TimedWait(g_sd_queue_lock, TimeSpan::FromNanoSeconds(static_cast<s64>(step_ns)));
                                }
                            } else if (g_sd_queue_active >= MaxConcurrentSdOps) {
                                g_sd_queue_cv.TimedWait(g_sd_queue_lock, TimeSpan::FromNanoSeconds(static_cast<s64>(NormalOverflowYieldNs)));
                            }
                            g_sd_queue_overflow_bypasses.fetch_add(1, std::memory_order_relaxed);
                        } else {
                            WaitNode node{ nullptr, nullptr, tier, is_write, false };
                            EnqueueWaitNodeLocked(std::addressof(node));
                            g_sd_queue_total_throttled.fetch_add(1, std::memory_order_relaxed);
                            if (home_prio) {
                                g_sd_queue_home_holds.fetch_add(1, std::memory_order_relaxed);
                            }

                            const u64 normal_deadline = now + NsToTicks(MaxNormalWaitNs);
                            while (true) {
                                now = NowTicks();
                                home_prio = RefreshHomePriorityLocked(now);
                                if (!home_prio && SelectNextEligibleLocked() == std::addressof(node)) {
                                    break;
                                }

                                const u64 eff_deadline = home_prio ? g_home_priority_deadline : normal_deadline;
                                if (now >= eff_deadline) {
                                    if (!home_prio) {
                                        g_sd_queue_overflow_bypasses.fetch_add(1, std::memory_order_relaxed);
                                        break;
                                    }
                                    /* home_prio expiro justo ahora -> reevaluar inmediatamente */
                                    RefreshHomePriorityLocked(NowTicks());
                                    continue;
                                }

                                const u64 rem_ns = std::max<u64>(1'000'000ULL, TicksToNs(eff_deadline - now));
                                const u64 step_ns = std::min<u64>(rem_ns, 100'000'000ULL);
                                g_sd_queue_cv.TimedWait(g_sd_queue_lock, TimeSpan::FromNanoSeconds(static_cast<s64>(step_ns)));
                            }
                            UnlinkWaitNodeLocked(std::addressof(node));
                        }
                    }

                    g_sd_queue_active++;
                    if (is_write) {
                        g_sd_queue_active_writes++;
                    }
                    if (tier == 0u) {
                        if (g_wait_count[1] > 0) {
                            g_interactive_burst++;
                        } else {
                            g_interactive_burst = 0;
                        }
                    } else {
                        g_interactive_burst = 0;
                    }
                    RecordPeakActiveLocked();
                    if (!g_home_priority_flag && SelectNextEligibleLocked() != nullptr) {
                        g_sd_queue_cv.Broadcast();
                    }
                    m_acquired = true;
                }
                ~ScopedSdQueueSlot() {
                    if (!m_acquired) {
                        return;
                    }
                    std::scoped_lock lk(g_sd_queue_lock);
                    if (g_sd_queue_active > 0) {
                        g_sd_queue_active--;
                    }
                    if (m_is_write && g_sd_queue_active_writes > 0) {
                        g_sd_queue_active_writes--;
                    }
                    g_sd_queue_cv.Broadcast();
                }
                ScopedSdQueueSlot(const ScopedSdQueueSlot &) = delete;
                ScopedSdQueueSlot &operator=(const ScopedSdQueueSlot &) = delete;
        };

        Slot *FindOrAllocSlot(u64 program_id) {
            if (program_id == 0) {
                program_id = 0xFFFFFFFFFFFFFFFFULL;
            }

            /* Fast-path sin bloqueo */
            for (size_t i = 0; i < TableCapacity; i++) {
                if (g_slots[i].program_id.load(std::memory_order_acquire) == program_id) {
                    return std::addressof(g_slots[i]);
                }
            }

            std::scoped_lock lk(g_alloc_lock);
            for (size_t i = 0; i < TableCapacity; i++) {
                if (g_slots[i].program_id.load(std::memory_order_relaxed) == program_id) {
                    return std::addressof(g_slots[i]);
                }
            }

            /* Buscar slot libre */
            for (size_t i = 0; i < TableCapacity; i++) {
                if (g_slots[i].program_id.load(std::memory_order_relaxed) == 0) {
                    g_slots[i].last_path[0] = '\0';
                    g_slots[i].program_id.store(program_id, std::memory_order_release);
                    return std::addressof(g_slots[i]);
                }
            }

            /* Reciclar el slot inactivo mas antiguo (sin sesiones ni handles activos) */
            size_t victim = TableCapacity;
            u64 oldest_tick = UINT64_MAX;
            for (size_t i = 0; i < TableCapacity; i++) {
                if (g_slots[i].active_fsp_sessions.load(std::memory_order_relaxed) == 0 &&
                    g_slots[i].active_sd_handles.load(std::memory_order_relaxed) == 0 &&
                    g_slots[i].in_flight_ops.load(std::memory_order_relaxed) == 0) {
                    const u64 t = g_slots[i].last_tick.load(std::memory_order_relaxed);
                    if (t < oldest_tick) {
                        oldest_tick = t;
                        victim = i;
                    }
                }
            }
            if (victim < TableCapacity) {
                Slot &s = g_slots[victim];
                s.total_ops.store(0, std::memory_order_relaxed);
                s.total_sd_mounts.store(0, std::memory_order_relaxed);
                s.read_bytes.store(0, std::memory_order_relaxed);
                s.write_bytes.store(0, std::memory_order_relaxed);
                s.cur_sec_bucket.store(0, std::memory_order_relaxed);
                s.ops_cur_sec.store(0, std::memory_order_relaxed);
                s.ops_prev_sec.store(0, std::memory_order_relaxed);
                s.last_op.store(0, std::memory_order_relaxed);
                s.flags.store(0, std::memory_order_relaxed);
                s.last_path[0] = '\0';
                s.program_id.store(program_id, std::memory_order_release);
                return std::addressof(s);
            }
            return nullptr;
        }

        void UpdateSlotPath(Slot *slot, const char *path) {
            if (!slot || !path || path[0] == '\0') return;
            /* Seqlock ligero: los escritores son raros por slot; si hay contencion, omitir copia de texto. */
            u32 seq = slot->path_seq.load(std::memory_order_relaxed);
            if ((seq & 1u) != 0) return;
            if (!slot->path_seq.compare_exchange_strong(seq, seq + 1u, std::memory_order_acquire)) {
                return;
            }
            const size_t len = std::strlen(path);
            if (len < sizeof(slot->last_path)) {
                std::memcpy(slot->last_path, path, len + 1);
            } else {
                /* Conservar los ultimos caracteres (son los mas utiles: nombre de archivo) */
                slot->last_path[0] = '.';
                slot->last_path[1] = '.';
                const size_t tail = sizeof(slot->last_path) - 3;
                std::memcpy(slot->last_path + 2, path + (len - tail), tail);
                slot->last_path[sizeof(slot->last_path) - 1] = '\0';
            }
            slot->path_seq.store(seq + 2u, std::memory_order_release);
        }

        void ReadSlotPath(const Slot &slot, char *dst, size_t dst_sz) {
            if (!dst || dst_sz == 0) return;
            dst[0] = '\0';
            for (int tries = 0; tries < 3; tries++) {
                const u32 seq1 = slot.path_seq.load(std::memory_order_acquire);
                if ((seq1 & 1u) != 0) continue;
                std::memcpy(dst, slot.last_path, std::min(dst_sz, sizeof(slot.last_path)));
                dst[dst_sz - 1] = '\0';
                const u32 seq2 = slot.path_seq.load(std::memory_order_acquire);
                if (seq1 == seq2) return;
            }
        }

        void BumpRate(Slot *slot, u64 now_tick) {
            if (!slot) return;
            const u64 sec = now_tick / TicksPerSecond;
            u64 cur = slot->cur_sec_bucket.load(std::memory_order_relaxed);
            if (cur == sec) {
                slot->ops_cur_sec.fetch_add(1, std::memory_order_relaxed);
            } else if (slot->cur_sec_bucket.compare_exchange_strong(cur, sec, std::memory_order_acq_rel)) {
                const u32 prev = slot->ops_cur_sec.exchange(1, std::memory_order_relaxed);
                slot->ops_prev_sec.store((sec == cur + 1) ? prev : 0u, std::memory_order_relaxed);
            } else {
                slot->ops_cur_sec.fetch_add(1, std::memory_order_relaxed);
            }
            slot->total_ops.fetch_add(1, std::memory_order_relaxed);
            slot->last_tick.store(now_tick, std::memory_order_relaxed);
        }

        u32 ComputeOpsPerSec(const Slot &slot, u64 now_sec) {
            const u64 cur = slot.cur_sec_bucket.load(std::memory_order_relaxed);
            if (cur == now_sec) {
                const u32 c = slot.ops_cur_sec.load(std::memory_order_relaxed);
                const u32 p = slot.ops_prev_sec.load(std::memory_order_relaxed);
                return std::max(c, p);
            }
            if (cur + 1 == now_sec) {
                return slot.ops_cur_sec.load(std::memory_order_relaxed);
            }
            return 0;
        }

        class ScopedOp final {
            private:
                Slot *m_slot;
            public:
                ScopedOp(Slot *slot, OpKind op, const char *path) : m_slot(slot) {
                    if (m_slot) {
                        m_slot->in_flight_ops.fetch_add(1, std::memory_order_acq_rel);
                        m_slot->last_op.store(static_cast<u8>(op), std::memory_order_relaxed);
                        if (path) UpdateSlotPath(m_slot, path);
                        BumpRate(m_slot, NowTicks());
                    }
                }
                ~ScopedOp() {
                    if (m_slot) {
                        m_slot->in_flight_ops.fetch_sub(1, std::memory_order_acq_rel);
                    }
                }
                void AddRead(u64 bytes) {
                    if (m_slot && bytes > 0) m_slot->read_bytes.fetch_add(bytes, std::memory_order_relaxed);
                }
                void AddWrite(u64 bytes) {
                    if (m_slot && bytes > 0) m_slot->write_bytes.fetch_add(bytes, std::memory_order_relaxed);
                }
        };

        class MonitoredFile final : public ams::fs::fsa::IFile {
            private:
                std::shared_ptr<::Service> m_fwd_keepalive;
                std::unique_ptr<ams::fs::fsa::IFile> m_base;
                Slot *m_slot;
                u64   m_program_id;
                bool  m_enforce_queue;
                char  m_path[48];
            public:
                MonitoredFile(std::unique_ptr<ams::fs::fsa::IFile> base, Slot *slot, u64 program_id, bool enforce_queue, const char *path, std::shared_ptr<::Service> fwd_keepalive = nullptr)
                    : m_fwd_keepalive(std::move(fwd_keepalive)), m_base(std::move(base)), m_slot(slot), m_program_id(program_id), m_enforce_queue(enforce_queue) {
                    m_path[0] = '\0';
                    if (path && path[0]) {
                        const size_t len = std::strlen(path);
                        if (len < sizeof(m_path)) {
                            std::memcpy(m_path, path, len + 1);
                        } else {
                            m_path[0] = '.';
                            m_path[1] = '.';
                            const size_t tail = sizeof(m_path) - 3;
                            std::memcpy(m_path + 2, path + (len - tail), tail);
                            m_path[sizeof(m_path) - 1] = '\0';
                        }
                    }
                }
                virtual ~MonitoredFile() override = default;
                virtual sf::cmif::DomainObjectId GetDomainObjectId() const override {
                    return sf::cmif::InvalidDomainObjectId;
                }
            protected:
                virtual Result DoRead(size_t *out, s64 offset, void *buffer, size_t size, const ams::fs::ReadOption &option) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Bulk, false);
                    ScopedOp op(m_slot, OpKind_Read, m_path);
                    const Result rc = m_base->Read(out, offset, buffer, size, option);
                    if (R_SUCCEEDED(rc) && out != nullptr) op.AddRead(*out);
                    R_RETURN(rc);
                }
                virtual Result DoGetSize(s64 *out) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Interactive, false);
                    R_RETURN(m_base->GetSize(out));
                }
                virtual Result DoFlush() override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Bulk, true);
                    ScopedOp op(m_slot, OpKind_Commit, m_path);
                    R_RETURN(m_base->Flush());
                }
                virtual Result DoWrite(s64 offset, const void *buffer, size_t size, const ams::fs::WriteOption &option) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Bulk, true);
                    ScopedOp op(m_slot, OpKind_Write, m_path);
                    const Result rc = m_base->Write(offset, buffer, size, option);
                    if (R_SUCCEEDED(rc)) op.AddWrite(size);
                    R_RETURN(rc);
                }
                virtual Result DoSetSize(s64 size) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Bulk, true);
                    R_RETURN(m_base->SetSize(size));
                }
                virtual Result DoOperateRange(void *dst, size_t dst_size, ams::fs::OperationId op_id, s64 offset, s64 size, const void *src, size_t src_size) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Interactive, false);
                    R_RETURN(m_base->OperateRange(dst, dst_size, op_id, offset, size, src, src_size));
                }
        };

        class MonitoredDirectory final : public ams::fs::fsa::IDirectory {
            private:
                std::shared_ptr<::Service> m_fwd_keepalive;
                std::unique_ptr<ams::fs::fsa::IDirectory> m_base;
                Slot *m_slot;
                u64   m_program_id;
                bool  m_enforce_queue;
                char  m_path[48];
            public:
                MonitoredDirectory(std::unique_ptr<ams::fs::fsa::IDirectory> base, Slot *slot, u64 program_id, bool enforce_queue, const char *path, std::shared_ptr<::Service> fwd_keepalive = nullptr)
                    : m_fwd_keepalive(std::move(fwd_keepalive)), m_base(std::move(base)), m_slot(slot), m_program_id(program_id), m_enforce_queue(enforce_queue) {
                    m_path[0] = '\0';
                    if (path && path[0]) {
                        const size_t len = std::strlen(path);
                        if (len < sizeof(m_path)) {
                            std::memcpy(m_path, path, len + 1);
                        } else {
                            m_path[0] = '.';
                            m_path[1] = '.';
                            const size_t tail = sizeof(m_path) - 3;
                            std::memcpy(m_path + 2, path + (len - tail), tail);
                            m_path[sizeof(m_path) - 1] = '\0';
                        }
                    }
                }
                virtual ~MonitoredDirectory() override = default;
                virtual sf::cmif::DomainObjectId GetDomainObjectId() const override {
                    return sf::cmif::InvalidDomainObjectId;
                }
            protected:
                virtual Result DoRead(s64 *out_count, ams::fs::DirectoryEntry *out_entries, s64 max_entries) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Interactive, false);
                    ScopedOp op(m_slot, OpKind_OpenDir, m_path);
                    R_RETURN(m_base->Read(out_count, out_entries, max_entries));
                }
                virtual Result DoGetEntryCount(s64 *out) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Interactive, false);
                    R_RETURN(m_base->GetEntryCount(out));
                }
        };

        class MonitoredFileSystem final : public ams::fs::fsa::IFileSystem {
            private:
                std::shared_ptr<::Service> m_fwd_keepalive;
                std::shared_ptr<ams::fs::fsa::IFileSystem> m_base;
                Slot *m_slot;
                u64   m_program_id;
                bool  m_enforce_queue;
            public:
                MonitoredFileSystem(std::shared_ptr<ams::fs::fsa::IFileSystem> base, u64 program_id, bool usb_overlay, bool deep_monitored, bool enforce_queue, std::shared_ptr<::Service> fwd_keepalive = nullptr)
                    : m_fwd_keepalive(std::move(fwd_keepalive)), m_base(std::move(base)), m_slot(FindOrAllocSlot(program_id)), m_program_id(program_id), m_enforce_queue(enforce_queue) {
                    RecordSdHandleOpen(program_id, usb_overlay, deep_monitored);
                    if (m_slot && enforce_queue) {
                        u8 fl = m_slot->flags.load(std::memory_order_relaxed);
                        m_slot->flags.store(static_cast<u8>(fl | Flag_QueueLimited), std::memory_order_relaxed);
                    }
                }
                virtual ~MonitoredFileSystem() override {
                    m_base.reset();
                    m_fwd_keepalive.reset();
                    RecordSdHandleClose(m_program_id);
                }
            protected:
                virtual Result DoCreateFile(const ams::fs::Path &path, s64 size, int flags) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Bulk, true);
                    ScopedOp op(m_slot, OpKind_Create, path.GetString());
                    const Result rc = m_base->CreateFile(path, size, flags);
                    if (R_SUCCEEDED(rc) && IsStratosHomeMarkerPath(path.GetString())) {
                        g_stratos_marker_tid.store(m_program_id, std::memory_order_release);
                    }
                    R_RETURN(rc);
                }
                virtual Result DoDeleteFile(const ams::fs::Path &path) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Bulk, true);
                    ScopedOp op(m_slot, OpKind_Delete, path.GetString());
                    const Result rc = m_base->DeleteFile(path);
                    if (IsStratosHomeMarkerPath(path.GetString())) {
                        u64 cur = m_program_id;
                        if (!g_stratos_marker_tid.compare_exchange_strong(cur, 0, std::memory_order_acq_rel)) {
                            g_stratos_marker_tid.store(0, std::memory_order_release);
                        }
                    }
                    R_RETURN(rc);
                }
                virtual Result DoCreateDirectory(const ams::fs::Path &path) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Bulk, true);
                    ScopedOp op(m_slot, OpKind_Create, path.GetString());
                    R_RETURN(m_base->CreateDirectory(path));
                }
                virtual Result DoDeleteDirectory(const ams::fs::Path &path) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Bulk, true);
                    ScopedOp op(m_slot, OpKind_Delete, path.GetString());
                    R_RETURN(m_base->DeleteDirectory(path));
                }
                virtual Result DoDeleteDirectoryRecursively(const ams::fs::Path &path) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Bulk, true);
                    ScopedOp op(m_slot, OpKind_Delete, path.GetString());
                    R_RETURN(m_base->DeleteDirectoryRecursively(path));
                }
                virtual Result DoRenameFile(const ams::fs::Path &old_path, const ams::fs::Path &new_path) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Bulk, true);
                    ScopedOp op(m_slot, OpKind_Rename, new_path.GetString());
                    R_RETURN(m_base->RenameFile(old_path, new_path));
                }
                virtual Result DoRenameDirectory(const ams::fs::Path &old_path, const ams::fs::Path &new_path) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Bulk, true);
                    ScopedOp op(m_slot, OpKind_Rename, new_path.GetString());
                    R_RETURN(m_base->RenameDirectory(old_path, new_path));
                }
                virtual Result DoGetEntryType(ams::fs::DirectoryEntryType *out, const ams::fs::Path &path) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Interactive, false);
                    ScopedOp op(m_slot, OpKind_Stat, path.GetString());
                    R_RETURN(m_base->GetEntryType(out, path));
                }
                virtual Result DoOpenFile(std::unique_ptr<ams::fs::fsa::IFile> *out_file, const ams::fs::Path &path, ams::fs::OpenMode mode) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Interactive, false);
                    ScopedOp op(m_slot, OpKind_Open, path.GetString());
                    std::unique_ptr<ams::fs::fsa::IFile> inner;
                    const Result rc = m_base->OpenFile(std::addressof(inner), path, mode);
                    if (R_SUCCEEDED(rc)) {
                        if ((static_cast<u32>(mode) & static_cast<u32>(ams::fs::OpenMode_Write)) != 0 &&
                            IsStratosHomeMarkerPath(path.GetString())) {
                            g_stratos_marker_tid.store(m_program_id, std::memory_order_release);
                        }
                        if (out_file != nullptr) {
                            *out_file = std::make_unique<MonitoredFile>(std::move(inner), m_slot, m_program_id, m_enforce_queue, path.GetString(), m_fwd_keepalive);
                        }
                    }
                    R_RETURN(rc);
                }
                virtual Result DoOpenDirectory(std::unique_ptr<ams::fs::fsa::IDirectory> *out_dir, const ams::fs::Path &path, ams::fs::OpenDirectoryMode mode) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Interactive, false);
                    ScopedOp op(m_slot, OpKind_OpenDir, path.GetString());
                    std::unique_ptr<ams::fs::fsa::IDirectory> inner;
                    const Result rc = m_base->OpenDirectory(std::addressof(inner), path, mode);
                    if (R_SUCCEEDED(rc) && out_dir != nullptr) {
                        *out_dir = std::make_unique<MonitoredDirectory>(std::move(inner), m_slot, m_program_id, m_enforce_queue, path.GetString(), m_fwd_keepalive);
                    }
                    R_RETURN(rc);
                }
                virtual Result DoCommit() override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Bulk, true);
                    ScopedOp op(m_slot, OpKind_Commit, "/");
                    R_RETURN(m_base->Commit());
                }
                virtual Result DoGetFreeSpaceSize(s64 *out, const ams::fs::Path &path) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Interactive, false);
                    R_RETURN(m_base->GetFreeSpaceSize(out, path));
                }
                virtual Result DoGetTotalSpaceSize(s64 *out, const ams::fs::Path &path) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Interactive, false);
                    R_RETURN(m_base->GetTotalSpaceSize(out, path));
                }
                virtual Result DoCleanDirectoryRecursively(const ams::fs::Path &path) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Bulk, true);
                    ScopedOp op(m_slot, OpKind_Delete, path.GetString());
                    R_RETURN(m_base->CleanDirectoryRecursively(path));
                }
                virtual Result DoGetFileTimeStampRaw(ams::fs::FileTimeStampRaw *out, const ams::fs::Path &path) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Interactive, false);
                    R_RETURN(m_base->GetFileTimeStampRaw(out, path));
                }
                virtual Result DoQueryEntry(char *dst, size_t dst_size, const char *src, size_t src_size, ams::fs::fsa::QueryId query, const ams::fs::Path &path) override {
                    ScopedSdQueueSlot qslot(m_program_id, m_enforce_queue, SdPriority_Interactive, false);
                    R_RETURN(m_base->QueryEntry(dst, dst_size, src, src_size, query, path));
                }
        };

        const char *OpNameShort(u8 op) {
            switch (op) {
                case OpKind_Mount:   return "MNT";
                case OpKind_Open:    return "OPN";
                case OpKind_Read:    return "RD";
                case OpKind_Write:   return "WR";
                case OpKind_OpenDir: return "DIR";
                case OpKind_Stat:    return "STA";
                case OpKind_Commit:  return "CMT";
                case OpKind_Create:  return "CRT";
                case OpKind_Delete:  return "DEL";
                case OpKind_Rename:  return "REN";
                default:             return "-";
            }
        }

        void BuildSnapshot(SnapshotWire &snap) {
            std::memset(std::addressof(snap), 0, sizeof(snap));
            const u64 now_tick = NowTicks();
            const u64 now_sec  = now_tick / TicksPerSecond;

            snap.magic              = SdMonMagic;
            snap.version            = SdMonVersion;
            snap.snapshot_tick      = now_tick;
            snap.deep_trace_enabled = IsDeepTraceEnabled() ? 1u : 0u;
            snap.usb_notify_seq     = vgc::usb::GetLatestUsbNotifySeq();

            std::vector<ProcEntryWire> all;
            all.reserve(TableCapacity);

            for (size_t i = 0; i < TableCapacity; i++) {
                const u64 pid = g_slots[i].program_id.load(std::memory_order_acquire);
                if (pid == 0) continue;

                ProcEntryWire e{};
                e.program_id          = pid;
                e.active_fsp_sessions = g_slots[i].active_fsp_sessions.load(std::memory_order_relaxed);
                e.active_sd_handles   = g_slots[i].active_sd_handles.load(std::memory_order_relaxed);
                e.in_flight_ops       = g_slots[i].in_flight_ops.load(std::memory_order_relaxed);
                e.ops_per_sec         = ComputeOpsPerSec(g_slots[i], now_sec);
                e.total_ops           = g_slots[i].total_ops.load(std::memory_order_relaxed);
                e.total_sd_mounts     = g_slots[i].total_sd_mounts.load(std::memory_order_relaxed);
                e.read_bytes          = g_slots[i].read_bytes.load(std::memory_order_relaxed);
                e.write_bytes         = g_slots[i].write_bytes.load(std::memory_order_relaxed);
                e.last_tick           = g_slots[i].last_tick.load(std::memory_order_relaxed);
                e.last_op             = g_slots[i].last_op.load(std::memory_order_relaxed);
                e.flags               = g_slots[i].flags.load(std::memory_order_relaxed);
                ReadSlotPath(g_slots[i], e.last_path, sizeof(e.last_path));

                if (e.active_fsp_sessions == 0 && e.active_sd_handles == 0 &&
                    e.in_flight_ops == 0 && e.total_sd_mounts == 0 && e.total_ops == 0) {
                    continue;
                }

                snap.total_fsp_sessions += e.active_fsp_sessions;
                snap.total_sd_handles   += e.active_sd_handles;
                snap.total_in_flight    += e.in_flight_ops;
                snap.total_ops_per_sec  += e.ops_per_sec;
                if (e.active_sd_handles > 0 || e.in_flight_ops > 0 || e.ops_per_sec > 0 ||
                    (e.active_fsp_sessions > 0 && e.total_sd_mounts > 0)) {
                    snap.active_proc_count++;
                }

                all.push_back(e);
            }

            /* Ordenar por: in_flight desc -> ops_per_sec desc -> active_sd_handles desc -> active_fsp_sessions desc -> last_tick desc */
            std::sort(all.begin(), all.end(), [](const ProcEntryWire &a, const ProcEntryWire &b) {
                if (a.in_flight_ops != b.in_flight_ops) return a.in_flight_ops > b.in_flight_ops;
                if (a.ops_per_sec != b.ops_per_sec)     return a.ops_per_sec > b.ops_per_sec;
                if (a.active_sd_handles != b.active_sd_handles) return a.active_sd_handles > b.active_sd_handles;
                if (a.total_sd_mounts != b.total_sd_mounts)     return a.total_sd_mounts > b.total_sd_mounts;
                if (a.active_fsp_sessions != b.active_fsp_sessions) return a.active_fsp_sessions > b.active_fsp_sessions;
                return a.last_tick > b.last_tick;
            });

            const size_t n = std::min(all.size(), MaxProcsOut);
            snap.entry_count = static_cast<u32>(n);
            for (size_t i = 0; i < n; i++) {
                snap.entries[i] = all[i];
            }
        }

        std::string FormatSnapshotText(const SnapshotWire &snap) {
            std::string out;
            out.reserve(1024);
            char line[192];
            std::snprintf(line, sizeof(line),
                          "[SDMON] deep=%u procs_sd=%u fsp_sess=%u sd_h=%u inflight=%u ops/s=%u q_wait=%u q_max=%u q_peak=%u q_throt=%llu q_home=%llu q_hent=%llu q_byp=%llu home=%u usb_seq=%u\n",
                          snap.deep_trace_enabled, snap.active_proc_count, snap.total_fsp_sessions,
                          snap.total_sd_handles, snap.total_in_flight, snap.total_ops_per_sec,
                          g_sd_queue_waiting.load(std::memory_order_relaxed),
                          MaxConcurrentSdOps,
                          g_sd_queue_peak_active.load(std::memory_order_relaxed),
                          static_cast<unsigned long long>(g_sd_queue_total_throttled.load(std::memory_order_relaxed)),
                          static_cast<unsigned long long>(g_sd_queue_home_holds.load(std::memory_order_relaxed)),
                          static_cast<unsigned long long>(g_sd_queue_home_enters.load(std::memory_order_relaxed)),
                          static_cast<unsigned long long>(g_sd_queue_overflow_bypasses.load(std::memory_order_relaxed)),
                          IsHomePriorityActive() ? 1u : 0u,
                          snap.usb_notify_seq);
            out += line;
            for (u32 i = 0; i < snap.entry_count && i < 12; i++) {
                const auto &e = snap.entries[i];
                std::snprintf(line, sizeof(line),
                              "  %016llX S=%u H=%u M=%llu IF=%u O/s=%u op=%s %s\n",
                              static_cast<unsigned long long>(e.program_id),
                              e.active_fsp_sessions, e.active_sd_handles,
                              static_cast<unsigned long long>(e.total_sd_mounts),
                              e.in_flight_ops, e.ops_per_sec,
                              OpNameShort(e.last_op),
                              e.last_path[0] ? e.last_path : "-");
                out += line;
            }
            return out;
        }

        class RamReadOnlyFile final : public ams::fs::fsa::IFile {
            private:
                std::vector<u8> m_data;
            public:
                explicit RamReadOnlyFile(std::vector<u8> &&data) : m_data(std::move(data)) {}
                virtual ~RamReadOnlyFile() override = default;
                virtual sf::cmif::DomainObjectId GetDomainObjectId() const override {
                    return sf::cmif::InvalidDomainObjectId;
                }
            protected:
                virtual Result DoRead(size_t *out, s64 offset, void *buffer, size_t size, const ams::fs::ReadOption &option) override {
                    AMS_UNUSED(option);
                    R_UNLESS(out != nullptr, ams::fs::ResultInvalidArgument());
                    if (offset < 0 || static_cast<size_t>(offset) >= m_data.size()) {
                        *out = 0;
                        R_SUCCEED();
                    }
                    const size_t avail = m_data.size() - static_cast<size_t>(offset);
                    const size_t to_copy = std::min(size, avail);
                    if (to_copy > 0 && buffer != nullptr) {
                        std::memcpy(buffer, m_data.data() + offset, to_copy);
                    }
                    *out = to_copy;
                    R_SUCCEED();
                }
                virtual Result DoGetSize(s64 *out) override {
                    R_UNLESS(out != nullptr, ams::fs::ResultInvalidArgument());
                    *out = static_cast<s64>(m_data.size());
                    R_SUCCEED();
                }
                virtual Result DoFlush() override { R_SUCCEED(); }
                virtual Result DoWrite(s64, const void *, size_t, const ams::fs::WriteOption &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoSetSize(s64) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoOperateRange(void *, size_t, ams::fs::OperationId, s64, s64, const void *, size_t) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
        };

        class SdMonVirtualFileSystem final : public ams::fs::fsa::IFileSystem {
            public:
                SdMonVirtualFileSystem() = default;
                virtual ~SdMonVirtualFileSystem() override = default;
            protected:
                virtual Result DoCreateFile(const ams::fs::Path &, s64, int) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoDeleteFile(const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoCreateDirectory(const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoDeleteDirectory(const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoDeleteDirectoryRecursively(const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoRenameFile(const ams::fs::Path &, const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoRenameDirectory(const ams::fs::Path &, const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoCleanDirectoryRecursively(const ams::fs::Path &) override { R_THROW(ams::fs::ResultUnsupportedOperation()); }
                virtual Result DoCommit() override { R_SUCCEED(); }
                virtual Result DoGetFreeSpaceSize(s64 *out, const ams::fs::Path &) override { if (out) *out = 0; R_SUCCEED(); }
                virtual Result DoGetTotalSpaceSize(s64 *out, const ams::fs::Path &) override { if (out) *out = 0; R_SUCCEED(); }
                virtual Result DoGetEntryType(ams::fs::DirectoryEntryType *out, const ams::fs::Path &path) override {
                    R_UNLESS(out != nullptr, ams::fs::ResultInvalidArgument());
                    const char *p = path.GetString();
                    if (std::strcmp(p, "/") == 0) {
                        *out = ams::fs::DirectoryEntryType_Directory;
                        R_SUCCEED();
                    }
                    if (std::strcmp(p, "/snapshot.bin") == 0 || std::strcmp(p, "/snapshot.txt") == 0) {
                        *out = ams::fs::DirectoryEntryType_File;
                        R_SUCCEED();
                    }
                    R_THROW(ams::fs::ResultPathNotFound());
                }
                virtual Result DoOpenFile(std::unique_ptr<ams::fs::fsa::IFile> *out_file, const ams::fs::Path &path, ams::fs::OpenMode) override {
                    R_UNLESS(out_file != nullptr, ams::fs::ResultInvalidArgument());
                    const char *p = path.GetString();
                    if (std::strcmp(p, "/snapshot.bin") == 0) {
                        SnapshotWire snap{};
                        BuildSnapshot(snap);
                        std::vector<u8> data(sizeof(snap));
                        std::memcpy(data.data(), std::addressof(snap), sizeof(snap));
                        *out_file = std::make_unique<RamReadOnlyFile>(std::move(data));
                        R_SUCCEED();
                    }
                    if (std::strcmp(p, "/snapshot.txt") == 0) {
                        SnapshotWire snap{};
                        BuildSnapshot(snap);
                        std::string txt = FormatSnapshotText(snap);
                        std::vector<u8> data(txt.begin(), txt.end());
                        *out_file = std::make_unique<RamReadOnlyFile>(std::move(data));
                        R_SUCCEED();
                    }
                    R_THROW(ams::fs::ResultPathNotFound());
                }
                virtual Result DoOpenDirectory(std::unique_ptr<ams::fs::fsa::IDirectory> *, const ams::fs::Path &, ams::fs::OpenDirectoryMode) override {
                    R_THROW(ams::fs::ResultUnsupportedOperation());
                }
        };

    }

    void NotifyQlaunchReady() {
        g_qlaunch_ready.store(true, std::memory_order_release);
    }

    bool IsDeepTraceEnabled() {
        if (!g_flag_checked.load(std::memory_order_acquire) && g_qlaunch_ready.load(std::memory_order_acquire)) {
            bool expected = false;
            if (g_flag_checked.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
                /* Solo se comprueba 1 sola vez tras arrancar qlaunch: bandera exclusiva en microSD de pruebas */
                if (mitm::fs::HasSdFile("/stratosnx_sdmon.flag")) {
                    g_deep_trace.store(true, std::memory_order_release);
                }
            }
        }
        return g_deep_trace.load(std::memory_order_acquire);
    }

    void SetDeepTraceEnabled(bool enabled) {
        g_flag_checked.store(true, std::memory_order_release);
        g_deep_trace.store(enabled, std::memory_order_release);
    }

    void ResetCounters() {
        for (size_t i = 0; i < TableCapacity; i++) {
            g_slots[i].total_ops.store(0, std::memory_order_relaxed);
            g_slots[i].read_bytes.store(0, std::memory_order_relaxed);
            g_slots[i].write_bytes.store(0, std::memory_order_relaxed);
            g_slots[i].ops_cur_sec.store(0, std::memory_order_relaxed);
            g_slots[i].ops_prev_sec.store(0, std::memory_order_relaxed);
            g_slots[i].cur_sec_bucket.store(0, std::memory_order_relaxed);
        }
    }

    void OnFspSessionOpen(u64 program_id) {
        if (Slot *s = FindOrAllocSlot(program_id)) {
            s->active_fsp_sessions.fetch_add(1, std::memory_order_relaxed);
            s->last_tick.store(NowTicks(), std::memory_order_relaxed);
        }
    }

    void OnFspSessionClose(u64 program_id) {
        if (Slot *s = FindOrAllocSlot(program_id)) {
            u32 prev = s->active_fsp_sessions.load(std::memory_order_relaxed);
            while (prev > 0 && !s->active_fsp_sessions.compare_exchange_weak(prev, prev - 1, std::memory_order_relaxed)) {}
            if (prev <= 1 && program_id != 0) {
                u64 expected = program_id;
                g_stratos_marker_tid.compare_exchange_strong(expected, 0, std::memory_order_acq_rel);
            }
        }
    }

    void RecordSdMount(u64 program_id, bool usb_overlay, bool deep_monitored) {
        if (Slot *s = FindOrAllocSlot(program_id)) {
            s->total_sd_mounts.fetch_add(1, std::memory_order_relaxed);
            u8 fl = s->flags.load(std::memory_order_relaxed);
            if (usb_overlay)    fl |= Flag_UsbOverlay;
            if (deep_monitored) fl |= Flag_DeepMonitored;
            s->flags.store(fl, std::memory_order_relaxed);
            s->last_op.store(static_cast<u8>(OpKind_Mount), std::memory_order_relaxed);
            s->last_tick.store(NowTicks(), std::memory_order_relaxed);
        }
    }

    void RecordSdHandleOpen(u64 program_id, bool usb_overlay, bool deep_monitored) {
        if (Slot *s = FindOrAllocSlot(program_id)) {
            s->active_sd_handles.fetch_add(1, std::memory_order_relaxed);
            u8 fl = s->flags.load(std::memory_order_relaxed);
            if (usb_overlay)    fl |= Flag_UsbOverlay;
            if (deep_monitored) fl |= Flag_DeepMonitored;
            s->flags.store(fl, std::memory_order_relaxed);
        }
    }

    void RecordSdHandleClose(u64 program_id) {
        if (Slot *s = FindOrAllocSlot(program_id)) {
            u32 prev = s->active_sd_handles.load(std::memory_order_relaxed);
            while (prev > 0 && !s->active_sd_handles.compare_exchange_weak(prev, prev - 1, std::memory_order_relaxed)) {}
        }
    }

    void RecordInternalSdOp(OpKind op, const char *path, u64 read_bytes, u64 write_bytes) {
        if (Slot *s = FindOrAllocSlot(AmsMitmProgramId)) {
            s->last_op.store(static_cast<u8>(op), std::memory_order_relaxed);
            if (path) UpdateSlotPath(s, path);
            BumpRate(s, NowTicks());
            if (read_bytes > 0)  s->read_bytes.fetch_add(read_bytes, std::memory_order_relaxed);
            if (write_bytes > 0) s->write_bytes.fetch_add(write_bytes, std::memory_order_relaxed);
        }
    }

    std::shared_ptr<ams::fs::fsa::IFileSystem> CreateMonitoredFileSystem(
        std::shared_ptr<ams::fs::fsa::IFileSystem> base,
        u64 program_id,
        bool usb_overlay,
        bool deep_monitored,
        bool enforce_queue_limit,
        std::shared_ptr<::Service> fwd_keepalive)
    {
        return std::make_shared<MonitoredFileSystem>(std::move(base), program_id, usb_overlay, deep_monitored, enforce_queue_limit, std::move(fwd_keepalive));
    }

    void BeginHomePriority(u64 running_tid) {
        /* 100% no bloqueante (0 ms): activa inmediatamente la ventana de prioridad HOME en RAM
         * sin retener al hilo principal del daemon esperando drenaje de apps de usuario. Las 1-2
         * ops ya dentro de fsp-srv terminan solas en milisegundos mientras ninguna nueva op de
         * app/USB/VGC entra durante el arranque de QLaunchMod (auto-expira <= 3 s). */
        std::scoped_lock lk(g_sd_queue_lock);
        const u64 now = NowTicks();
        g_home_priority_flag = true;
        g_home_priority_deadline = now + NsToTicks(HomePriorityMaxNs);
        g_home_enter_tick = now;
        g_home_enter_tid = running_tid;
        g_home_stall_logged = false;
        g_home_priority_atomic.store(true, std::memory_order_release);
        g_sd_queue_home_enters.fetch_add(1, std::memory_order_relaxed);
    }

    void EndHomePriority() {
        std::scoped_lock lk(g_sd_queue_lock);
        g_home_priority_flag = false;
        g_home_priority_deadline = 0;
        g_home_enter_tick = 0;
        g_home_enter_tid = 0;
        g_home_stall_logged = false;
        g_home_priority_atomic.store(false, std::memory_order_release);
        g_sd_queue_cv.Broadcast();
    }

    bool IsHomePriorityActive() {
        if (!g_home_priority_atomic.load(std::memory_order_acquire)) {
            return false;
        }
        std::scoped_lock lk(g_sd_queue_lock);
        return RefreshHomePriorityLocked(NowTicks());
    }

    void SetVirtualDomainCounters(const std::atomic<u32> *vgc_active, const std::atomic<u32> *sdq_active) {
        g_vgc_dom_active_ptr.store(vgc_active, std::memory_order_release);
        g_sdq_dom_active_ptr.store(sdq_active, std::memory_order_release);
    }

    void PollHomePriorityStallDiag() {
        if (!g_home_priority_atomic.load(std::memory_order_acquire)) {
            return;
        }
        u64 elapsed_ms = 0;
        u64 tid = 0;
        u32 q_act = 0;
        u32 q_wr = 0;
        u32 q_wait = 0;
        {
            std::scoped_lock lk(g_sd_queue_lock);
            const u64 now = NowTicks();
            if (!g_home_priority_flag || g_home_stall_logged || g_home_enter_tick == 0) {
                return;
            }
            const u64 elapsed_ns = (now > g_home_enter_tick) ? TicksToNs(now - g_home_enter_tick) : 0;
            if (elapsed_ns < HomeStallDiagNs) {
                return;
            }
            g_home_stall_logged = true;
            elapsed_ms = elapsed_ns / 1'000'000ULL;
            tid = g_home_enter_tid;
            q_act = g_sd_queue_active;
            q_wr = g_sd_queue_active_writes;
            q_wait = g_wait_count[0] + g_wait_count[1];
        }

        SnapshotWire snap{};
        BuildSnapshot(snap);
        const auto *vgc_ptr = g_vgc_dom_active_ptr.load(std::memory_order_acquire);
        const auto *sdq_ptr = g_sdq_dom_active_ptr.load(std::memory_order_acquire);
        const u32 vgc_ids = vgc_ptr ? vgc_ptr->load(std::memory_order_relaxed) : 0u;
        const u32 sdq_ids = sdq_ptr ? sdq_ptr->load(std::memory_order_relaxed) : 0u;

        vgc::VgcLog("[mitm][SDMON][ERR] HOME stall %llums tid=0x%016llX fsp=%u sdh=%u infl=%u q_act=%u q_wr=%u q_w=%u vgc_id=%u sdq_id=%u",
                    static_cast<unsigned long long>(elapsed_ms),
                    static_cast<unsigned long long>(tid),
                    snap.total_fsp_sessions, snap.total_sd_handles, snap.total_in_flight,
                    q_act, q_wr, q_wait, vgc_ids, sdq_ids);
        for (u32 i = 0; i < snap.entry_count && i < 4u; i++) {
            const auto &e = snap.entries[i];
            vgc::VgcLog("[mitm][SDMON][ERR]   #%u pid=0x%016llX S=%u H=%u IF=%u O/s=%u op=%s %s",
                        i,
                        static_cast<unsigned long long>(e.program_id),
                        e.active_fsp_sessions, e.active_sd_handles, e.in_flight_ops, e.ops_per_sec,
                        OpNameShort(e.last_op), e.last_path[0] ? e.last_path : "-");
        }
    }

    bool IsStratosMarkerActiveForTid(u64 program_id) {
        if (program_id == 0) return false;
        return g_stratos_marker_tid.load(std::memory_order_acquire) == program_id;
    }

    void ClearStratosMarker() {
        g_stratos_marker_tid.store(0, std::memory_order_release);
    }

    bool TryHandleControlPath(const char *path, u64 program_id, Result *out_rc) {
        if (!path || !out_rc) return false;
        if (std::strcmp(path, "@SdMon:home_enter") == 0) {
            BeginHomePriority(program_id);
            if (IsStratosMarkerActiveForTid(program_id)) {
                *out_rc = ams::fs::ResultPathAlreadyExists();
            } else {
                *out_rc = ams::fs::ResultPathNotFound();
            }
            return true;
        }
        if (std::strcmp(path, "@SdMon:home_exit") == 0) {
            EndHomePriority();
            *out_rc = ams::fs::ResultPathNotFound();
            return true;
        }
        return false;
    }

    bool IsSdMonPath(const char *path) {
        if (!path) return false;
        return std::strncmp(path, "@SdMon:", 7) == 0;
    }

    Result OpenSdMonFileSystem(const char *path, std::shared_ptr<ams::fs::fsa::IFileSystem> *out_fs) {
        R_UNLESS(path != nullptr && out_fs != nullptr, ams::fs::ResultInvalidArgument());
        if (std::strcmp(path, "@SdMon:on") == 0) {
            SetDeepTraceEnabled(true);
        } else if (std::strcmp(path, "@SdMon:off") == 0) {
            SetDeepTraceEnabled(false);
        } else if (std::strcmp(path, "@SdMon:reset") == 0) {
            ResetCounters();
        } else if (std::strcmp(path, "@SdMon:home_enter") == 0) {
            BeginHomePriority();
        } else if (std::strcmp(path, "@SdMon:home_exit") == 0) {
            EndHomePriority();
        }
        auto vfs = std::make_shared<SdMonVirtualFileSystem>();
        R_UNLESS(vfs != nullptr, ams::fs::ResultAllocationMemoryFailedNew());
        *out_fs = std::move(vfs);
        R_SUCCEED();
    }

}
