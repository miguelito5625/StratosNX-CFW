#pragma once
#include <chrono>
#include <cstdio>
#include <cstdarg>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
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
        stop_writer(self);
        std::lock_guard<std::mutex> fileLock(self.m_fileMutex);
        close_current_file(self);
    }

    static void log(const char* fmt, ...) {
        char buf[512];
        va_list args;
        va_start(args, fmt);
        std::vsnprintf(buf, sizeof(buf), fmt, args);
        va_end(args);

        char timestamp[32];
        log_detail::format_line_timestamp(timestamp, sizeof(timestamp));

        auto& self = inst();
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

    static std::ios::openmode canTruncateMode(bool canTruncate) {
        return canTruncate ? std::ios::out | std::ios::trunc
                           : std::ios::out | std::ios::app;
    }

    static void open_file_locked(FileLog& self, const char* tag, bool allowRotate) {
        close_current_file(self);

        char path[256];
        log_detail::build_current_log_path(path, sizeof(path), LOG_DIR, tag, LOG_EXTENSION);

        bool can_truncate = false;
        if (allowRotate) {
            log_detail::ensure_log_dir(LOG_DIR);
            can_truncate = log_detail::rotate_current_log(
                LOG_DIR, tag, LOG_EXTENSION, MAX_ARCHIVED_LOGS);
            self.m_file.open(path, canTruncateMode(can_truncate));
        } else {
            // Fast path for HOME returns: append directly when directory exists.
            self.m_file.open(path, std::ios::out | std::ios::app);
            if (!self.m_file.is_open()) {
                log_detail::ensure_log_dir(LOG_DIR);
                self.m_file.clear();
                self.m_file.open(path, std::ios::out | std::ios::app);
            }
        }

        if (self.m_file.is_open()) {
            char timestamp[32];
            log_detail::format_line_timestamp(timestamp, sizeof(timestamp));
            self.m_file << '[' << timestamp << "] === " << tag << " log start ===\n";
            self.m_file.flush();
        }
    }

public:
    // Wait up to timeoutMs for queued lines to reach the SD card without
    // ever deadlocking the caller if SD/fsp-srv I/O is temporarily stalled.
    static bool flush(uint64_t timeoutMs = 250) {
        auto& self = inst();
        {
            std::unique_lock<std::mutex> queueLock(self.m_queueMutex);
            const bool drained = self.m_drainedCv.wait_for(
                queueLock,
                std::chrono::milliseconds(timeoutMs),
                [&self]() {
                    return !self.m_writerRunning ||
                           (!self.m_pendingOpen && self.m_pendingLines.empty() && !self.m_writerBusy);
                });
            if (!drained)
                return false;
        }
        std::unique_lock<std::mutex> fileLock(self.m_fileMutex, std::try_to_lock);
        if (!fileLock.owns_lock())
            return false;
        if (self.m_file.is_open())
            self.m_file.flush();
        return true;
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
        for (;;) {
            size_t droppedLines = 0;
            {
                std::unique_lock<std::mutex> queueLock(self.m_queueMutex);
                self.m_queueCv.wait(queueLock, [&self]() {
                    return self.m_stop || !self.m_pendingLines.empty();
                });
                if (self.m_pendingLines.empty() && self.m_stop)
                    break;

                self.m_writerBusy = true;
                droppedLines = self.m_droppedLines;
                self.m_droppedLines = 0;
                batch.reserve(self.m_pendingLines.size() + (droppedLines ? 1 : 0));
                while (!self.m_pendingLines.empty()) {
                    batch.push_back(std::move(self.m_pendingLines.front()));
                    self.m_pendingLines.pop_front();
                }
            }

            {
                std::lock_guard<std::mutex> fileLock(self.m_fileMutex);
                if (self.m_file.is_open()) {
                    if (droppedLines)
                        self.m_file << "[log] dropped " << droppedLines
                                    << " pending lines while SD was busy\n";
                    for (const auto& line : batch)
                        self.m_file << line << '\n';
                    self.m_file.flush();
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
        if (!self.m_file.is_open())
            return;

        char timestamp[32];
        log_detail::format_line_timestamp(timestamp, sizeof(timestamp));
        self.m_file << '[' << timestamp << "] === log end ===\n";
        self.m_file.close();
    }

    std::mutex m_queueMutex;
    std::mutex m_fileMutex;
    std::condition_variable m_queueCv;
    std::condition_variable m_drainedCv;
    std::deque<std::string> m_pendingLines;
    std::thread m_writer;
    bool m_stop = true;
    bool m_acceptLogs = false;
    bool m_writerBusy = false;
    bool m_writerRunning = false;
    bool m_pendingOpen = false;
    bool m_pendingAllowRotate = true;
    std::string m_pendingTag;
    size_t m_droppedLines = 0;
    std::ofstream m_file;
};

}
