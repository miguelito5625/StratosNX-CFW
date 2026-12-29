#pragma once
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <fcntl.h>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <vector>
#include <switchu/log_utils.hpp>
#include <switch.h>

namespace switchu {

class FileLog {
public:
    static constexpr const char* LOG_DIR = "sdmc:/config/SwitchU";
    static constexpr const char* LOG_EXTENSION = ".log";
    static constexpr size_t MAX_LOG_FILES = 5;
    static constexpr size_t MAX_ARCHIVED_LOGS = MAX_LOG_FILES - 1;
    static constexpr size_t MAX_PENDING_LINES = 2048;

    static void open(const char* tag, bool allowRotate = true, bool asyncOpen = false) {
        auto& self = inst();
        stop_writer(self);

        if (!asyncOpen) {
            std::lock_guard<std::mutex> fileLock(self.m_fileMutex);
            open_file_locked(self, tag, allowRotate);
        }

        {
            std::lock_guard<std::mutex> queueLock(self.m_queueMutex);
            self.m_stop = false;
            self.m_acceptLogs = true;
            self.m_writerBusy = false;
            self.m_writerRunning = true;
            self.m_droppedLines = 0;
            self.m_pendingOpen = asyncOpen;
            self.m_pendingTag = tag ? tag : "";
            self.m_pendingAllowRotate = allowRotate;
        }
        self.m_writer = std::thread([&self]() { writer_loop(self); });
    }

    // Cold-boot housekeeping: only rotates if the active log already exceeds
    // the 1 MiB threshold, avoiding directory scans on every HOME return.
    static void rotateIfOversized(const char* tag) {
        if (!tag || !tag[0])
            return;
        char path[256];
        log_detail::build_current_log_path(path, sizeof(path), LOG_DIR, tag, LOG_EXTENSION);
        std::error_code ec;
        const std::uintmax_t size = std::filesystem::file_size(path, ec);
        if (ec || size < (1024u * 1024u))
            return;
        open(tag, /*allowRotate=*/true, /*asyncOpen=*/false);
    }

    static void logCommit(const char* fmt, ...) {
        char buf[512];
        va_list args;
        va_start(args, fmt);
        std::vsnprintf(buf, sizeof(buf), fmt, args);
        va_end(args);
        log("%s", buf);
        // Bounded best-effort flush: never deadlock the caller (e.g. daemon
        // main loop, HOME recovery or watchdog) if SD I/O stalls.
        // Explicit filesystem commits remain reserved for power transitions.
        flush(150);
    }

    static void close() {
        auto& self = inst();
        {
            std::lock_guard<std::mutex> queueLock(self.m_queueMutex);
            self.m_sdWritesPaused.store(false, std::memory_order_release);
            self.m_sdPauseDeadline = {};
            self.m_stallFsyncActive = false;
            self.m_stallFsyncUntil = {};
        }
        stop_writer(self);
        std::lock_guard<std::mutex> fileLock(self.m_fileMutex);
        close_current_file(self);
    }

    // Temporarily buffer log lines in RAM without issuing sdmc: writes during a
    // HOME transition. When paused=true with maxPauseMs > 0 (default 1500 ms),
    // the background writer auto-resumes if the main thread ever stalls longer
    // than maxPauseMs and enables per-batch fsync (fsFileFlush, never fsdevCommitDevice)
    // so every breadcrumb line up to the stall survives a hard power-off.
    static void setSdWritesPaused(bool paused, uint64_t maxPauseMs = 1500) {
        auto& self = inst();
        {
            std::lock_guard<std::mutex> queueLock(self.m_queueMutex);
            self.m_sdWritesPaused.store(paused, std::memory_order_release);
            if (paused && maxPauseMs > 0) {
                self.m_sdPauseDeadline =
                    std::chrono::steady_clock::now() + std::chrono::milliseconds(maxPauseMs);
            } else {
                self.m_sdPauseDeadline = {};
                if (!paused) {
                    self.m_stallFsyncActive = false;
                    self.m_stallFsyncUntil = {};
                }
            }
        }
        self.m_queueCv.notify_all();
    }

    static bool isSdWritesPaused() {
        return inst().m_sdWritesPaused.load(std::memory_order_acquire);
    }

    static void log(const char* fmt, ...) {
        auto& self = inst();
        if (!self.m_logEnabled.load(std::memory_order_acquire))
            return;
        const int lvl = self.m_logLevel.load(std::memory_order_acquire);
        if (lvl <= 0)
            return;

        char buf[512];
        va_list args;
        va_start(args, fmt);
        std::vsnprintf(buf, sizeof(buf), fmt, args);
        va_end(args);

        if (lvl == 1 && !shouldKeepAtCompactLevel(buf))
            return;

        char timestamp[32];
        log_detail::format_line_timestamp(timestamp, sizeof(timestamp));

        std::lock_guard<std::mutex> queueLock(self.m_queueMutex);
        if (!self.m_acceptLogs)
            return;
        if (self.m_pendingLines.size() >= MAX_PENDING_LINES) {
            self.m_pendingLines.pop_front();
            ++self.m_droppedLines;
        }
        self.m_pendingLines.emplace_back(std::string("[") + timestamp + "] " + buf);
        self.m_queueCv.notify_one();
    }

private:
    static FileLog& inst() { static FileLog s; return s; }

    static void write_all(int fd, const char* data, size_t len) {
        if (fd < 0 || !data || len == 0) return;
        size_t off = 0;
        while (off < len) {
            const ssize_t w = ::write(fd, data + off, len - off);
            if (w <= 0) break;
            off += static_cast<size_t>(w);
        }
    }

    static bool strEqCI(const char* a, const char* b) {
        if (!a || !b) return false;
        while (*a && *b) {
            if (std::tolower(static_cast<unsigned char>(*a)) != std::tolower(static_cast<unsigned char>(*b)))
                return false;
            ++a;
            ++b;
        }
        return *a == '\0' && *b == '\0';
    }

    static void trimIni(char* s) {
        if (!s) return;
        size_t len = std::strlen(s);
        while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t'))
            s[--len] = '\0';
        char* p = s;
        while (*p == ' ' || *p == '\t') ++p;
        if (p != s) std::memmove(s, p, std::strlen(p) + 1);
    }

    static void loadStratosIniConfigLocked(FileLog& self) {
        if (self.m_iniLoaded) return;
        self.m_iniLoaded = true;
        int level = 1;
        bool enableHome = true;

        std::FILE* f = std::fopen("sdmc:/stratosnx.ini", "r");
        if (f) {
            char section[32] = {};
            char line[256] = {};
            bool first = true;
            while (std::fgets(line, sizeof(line), f)) {
                char* cur = line;
                if (first) {
                    first = false;
                    if (static_cast<unsigned char>(cur[0]) == 0xEF &&
                        static_cast<unsigned char>(cur[1]) == 0xBB &&
                        static_cast<unsigned char>(cur[2]) == 0xBF) {
                        cur += 3;
                    }
                }
                trimIni(cur);
                if (cur[0] == '\0' || cur[0] == ';' || cur[0] == '#') continue;
                if (cur[0] == '[') {
                    char* rb = std::strchr(cur, ']');
                    if (rb) {
                        *rb = '\0';
                        std::strncpy(section, cur + 1, sizeof(section) - 1);
                        section[sizeof(section) - 1] = '\0';
                        trimIni(section);
                    }
                    continue;
                }
                char* eq = std::strchr(cur, '=');
                if (!eq) continue;
                *eq = '\0';
                char* key = cur;
                char* val = eq + 1;
                if (char* c = std::strchr(val, ';')) *c = '\0';
                if (char* c = std::strchr(val, '#')) *c = '\0';
                trimIni(key);
                trimIni(val);
                if (section[0] == '\0' || strEqCI(section, "logs")) {
                    if (strEqCI(key, "log_level")) {
                        if (val[0] == '0') level = 0;
                        else if (val[0] == '1') level = 1;
                        else if (val[0] >= '2' && val[0] <= '9') level = 2;
                    } else if (strEqCI(key, "log_homenx")) {
                        enableHome = !(std::strcmp(val, "0") == 0 || strEqCI(val, "false") || strEqCI(val, "off"));
                    }
                }
            }
            std::fclose(f);
        }

        self.m_logLevel.store(level, std::memory_order_release);
        self.m_logEnabled.store(level > 0 && enableHome, std::memory_order_release);
    }

    static bool shouldKeepAtCompactLevel(const char* msg) {
        if (!msg || !msg[0]) return false;
        // Always keep errors, warnings, watchdogs, recovery, HOME & app lifecycle.
        if (std::strstr(msg, "FAIL") || std::strstr(msg, "fail") ||
            std::strstr(msg, "ERR")  || std::strstr(msg, "WARN") ||
            std::strstr(msg, "watchdog") || std::strstr(msg, "recovery") ||
            std::strstr(msg, "timed out") || std::strstr(msg, "stopped") ||
            std::strstr(msg, "[power]") || std::strstr(msg, "Sleep") || std::strstr(msg, "Wakeup"))
            return true;
        // Filter high-frequency / boilerplate chatter in production (log_level=1).
        static constexpr const char* kDropPrefixes[] = {
            "[battery] notify",
            "[notify] push",
            "[views] checked",
            "[views] skipping",
            "[views] app record event",
            "[event] PSM",
            "[event] ApplicationRecord",
            "[catalog] rebuilt",
            "[menu_la] create begin",
            "[menu_la] create ok",
            "[menu_la] external content ready",
            "[menu_la] prepare done",
            "[menu_la] start begin",
            "[menu_la] PushStatus ok",
            "[menu_la] holder start call",
            "[ecs] RegisterExternalCode ok",
            "[ecs] unregistered",
            "[smi] command=",
            "[smi] menu closing",
            "[smi] launch ",
            "[ae] msg=",
            "[ae] RequestToGetForeground rc=0x0",
            "[ae] HOME waiting",
            "[app] launch metadata",
            "[app] session=",
            "[menu] shader path:",
            "[menu] nsInitialize OK",
            "[menu] __nx_win_init done",
            "[menu] main() entry",
            "[menu] start mode=",
            "[menu] app.initialize...",
            "[menu] app.run...",
            "[menu] app.shutdown...",
            "[main] SDL_Init",
            "[main] TTF_Init",
            "[main] creating app...",
            "[launcher] startup status:",
            "[launcher] command sent;",
            "[themeshop] http runtime ready",
            "[homebrew] found ",
        };
        for (const char* p : kDropPrefixes) {
            if (std::strncmp(msg, p, std::strlen(p)) == 0) {
                // Keep [app] session= launch/stop/finished/resume summaries
                if (std::strncmp(p, "[app] session=", 14) == 0 &&
                    (std::strstr(msg, " launch ") || std::strstr(msg, " stop ") || std::strstr(msg, " finished ")))
                    return true;
                return false;
            }
        }
        return true;
    }

    static void open_file_locked(FileLog& self, const char* tag, bool allowRotate) {
        close_current_file(self);
        loadStratosIniConfigLocked(self);
        if (!self.m_logEnabled.load(std::memory_order_acquire))
            return;

        char path[256];
        log_detail::build_current_log_path(path, sizeof(path), LOG_DIR, tag, LOG_EXTENSION);

        bool can_truncate = false;
        if (allowRotate) {
            log_detail::ensure_log_dir(LOG_DIR);
            can_truncate = log_detail::rotate_current_log(
                LOG_DIR, tag, LOG_EXTENSION, MAX_ARCHIVED_LOGS);
            const int flags = O_WRONLY | O_CREAT | (can_truncate ? O_TRUNC : O_APPEND);
            self.m_fd = ::open(path, flags, 0644);
        } else {
            // Fast path for HOME returns: append directly when directory exists.
            self.m_fd = ::open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
            if (self.m_fd < 0) {
                log_detail::ensure_log_dir(LOG_DIR);
                self.m_fd = ::open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
            }
        }

        if (self.m_fd >= 0) {
            char timestamp[32];
            log_detail::format_line_timestamp(timestamp, sizeof(timestamp));
            char hdr[128];
            const int n = std::snprintf(hdr, sizeof(hdr), "[%s] === %s log start ===\n", timestamp, tag ? tag : "");
            if (n > 0) {
                write_all(self.m_fd, hdr, static_cast<size_t>(std::min<int>(n, static_cast<int>(sizeof(hdr) - 1))));
            }
        }
    }

public:
    // Wait up to timeoutMs for queued lines to reach the SD card without
    // ever deadlocking the caller if SD/fsp-srv I/O is temporarily stalled.
    static bool flush(uint64_t timeoutMs = 250) {
        auto& self = inst();
        if (self.m_sdWritesPaused.load(std::memory_order_acquire))
            return false;
        {
            std::unique_lock<std::mutex> queueLock(self.m_queueMutex);
            const bool drained = self.m_drainedCv.wait_for(
                queueLock,
                std::chrono::milliseconds(timeoutMs),
                [&self]() {
                    return !self.m_writerRunning ||
                           self.m_sdWritesPaused.load(std::memory_order_acquire) ||
                           (!self.m_pendingOpen && self.m_pendingLines.empty() && !self.m_writerBusy);
                });
            if (!drained || self.m_sdWritesPaused.load(std::memory_order_acquire))
                return false;
        }
        std::unique_lock<std::mutex> fileLock(self.m_fileMutex, std::try_to_lock);
        if (!fileLock.owns_lock())
            return false;
        return self.m_fd >= 0;
    }

private:
    static void writer_loop(FileLog& self) {
        {
            bool needOpen = false;
            bool allowRotate = false;
            std::string tag;
            {
                std::lock_guard<std::mutex> queueLock(self.m_queueMutex);
                if (self.m_pendingOpen) {
                    needOpen = true;
                    allowRotate = self.m_pendingAllowRotate;
                    tag = self.m_pendingTag;
                    self.m_writerBusy = true;
                }
            }
            if (needOpen) {
                {
                    std::lock_guard<std::mutex> fileLock(self.m_fileMutex);
                    open_file_locked(self, tag.c_str(), allowRotate);
                }
                std::lock_guard<std::mutex> queueLock(self.m_queueMutex);
                self.m_pendingOpen = false;
                self.m_writerBusy = false;
                if (self.m_pendingLines.empty())
                    self.m_drainedCv.notify_all();
            }
        }

        std::vector<std::string> batch;
        std::string chunk;
        for (;;) {
            size_t droppedLines = 0;
            bool doFsync = false;
            {
                std::unique_lock<std::mutex> queueLock(self.m_queueMutex);
                for (;;) {
                    if (self.m_stop)
                        break;
                    const bool paused = self.m_sdWritesPaused.load(std::memory_order_acquire);
                    if (!paused) {
                        if (!self.m_pendingLines.empty())
                            break;
                        self.m_queueCv.wait(queueLock);
                        continue;
                    }
                    // Paused: auto-expire on deadline so a stalled main thread never hides logs.
                    if (self.m_sdPauseDeadline != std::chrono::steady_clock::time_point{}) {
                        const auto now = std::chrono::steady_clock::now();
                        if (now >= self.m_sdPauseDeadline) {
                            self.m_sdWritesPaused.store(false, std::memory_order_release);
                            self.m_sdPauseDeadline = {};
                            self.m_stallFsyncActive = true;
                            self.m_stallFsyncUntil = now + std::chrono::seconds(10);
                            char ts[32];
                            log_detail::format_line_timestamp(ts, sizeof(ts));
                            self.m_pendingLines.emplace_front(
                                std::string("[") + ts + "] [log] sd-pause auto-expired (1500ms); flushing breadcrumbs via fsync");
                            break;
                        }
                        self.m_queueCv.wait_until(queueLock, self.m_sdPauseDeadline);
                    } else {
                        self.m_queueCv.wait(queueLock);
                    }
                }
                if (self.m_pendingLines.empty() && self.m_stop)
                    break;
                if (self.m_sdWritesPaused.load(std::memory_order_acquire) && !self.m_stop)
                    continue;

                if (self.m_stallFsyncActive) {
                    if (std::chrono::steady_clock::now() < self.m_stallFsyncUntil) {
                        doFsync = true;
                    } else {
                        self.m_stallFsyncActive = false;
                        self.m_stallFsyncUntil = {};
                    }
                }

                self.m_writerBusy = true;
                droppedLines = self.m_droppedLines;
                self.m_droppedLines = 0;
                batch.reserve(self.m_pendingLines.size() + (droppedLines ? 1 : 0));
                while (!self.m_pendingLines.empty()) {
                    batch.push_back(std::move(self.m_pendingLines.front()));
                    self.m_pendingLines.pop_front();
                }
            }

            chunk.clear();
            if (droppedLines) {
                char dropBuf[96];
                const int dn = std::snprintf(dropBuf, sizeof(dropBuf), "[log] dropped %zu pending lines while SD was busy\n", droppedLines);
                if (dn > 0) chunk.append(dropBuf, static_cast<size_t>(dn));
            }
            for (const auto& line : batch) {
                chunk.append(line);
                chunk.push_back('\n');
            }

            {
                std::lock_guard<std::mutex> fileLock(self.m_fileMutex);
                if (self.m_fd >= 0 && !chunk.empty()) {
                    write_all(self.m_fd, chunk.data(), chunk.size());
                    if (doFsync) {
                        // Stall-only fsFileFlush on this log handle (never fsdevCommitDevice,
                        // never on normal HOME transitions, always off the main thread).
                        ::fsync(self.m_fd);
                    }
                }
            }
            batch.clear();

            {
                std::lock_guard<std::mutex> queueLock(self.m_queueMutex);
                self.m_writerBusy = false;
                if (self.m_pendingLines.empty())
                    self.m_drainedCv.notify_all();
            }
        }

        std::lock_guard<std::mutex> queueLock(self.m_queueMutex);
        self.m_writerBusy = false;
        self.m_writerRunning = false;
        self.m_pendingOpen = false;
        self.m_drainedCv.notify_all();
    }

    static void stop_writer(FileLog& self) {
        {
            std::lock_guard<std::mutex> queueLock(self.m_queueMutex);
            self.m_acceptLogs = false;
            self.m_stop = true;
            self.m_queueCv.notify_all();
        }
        if (self.m_writer.joinable())
            self.m_writer.join();
    }

    static void close_current_file(FileLog& self) {
        if (self.m_fd < 0)
            return;

        char timestamp[32];
        log_detail::format_line_timestamp(timestamp, sizeof(timestamp));
        char footer[96];
        const int n = std::snprintf(footer, sizeof(footer), "[%s] === log end ===\n", timestamp);
        if (n > 0) {
            write_all(self.m_fd, footer, static_cast<size_t>(std::min<int>(n, static_cast<int>(sizeof(footer) - 1))));
        }
        ::close(self.m_fd);
        self.m_fd = -1;
    }

    std::mutex m_queueMutex;
    std::mutex m_fileMutex;
    std::condition_variable m_queueCv;
    std::condition_variable m_drainedCv;
    std::deque<std::string> m_pendingLines;
    std::thread m_writer;
    std::atomic<int> m_logLevel{1};
    std::atomic<bool> m_logEnabled{true};
    std::atomic<bool> m_sdWritesPaused{false};
    std::chrono::steady_clock::time_point m_sdPauseDeadline{};
    bool m_stallFsyncActive = false;
    std::chrono::steady_clock::time_point m_stallFsyncUntil{};
    bool m_iniLoaded = false;
    bool m_stop = true;
    bool m_acceptLogs = false;
    bool m_writerBusy = false;
    bool m_writerRunning = false;
    bool m_pendingOpen = false;
    bool m_pendingAllowRotate = true;
    std::string m_pendingTag;
    size_t m_droppedLines = 0;
    int m_fd = -1;
};

}
