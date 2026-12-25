#pragma once

#include "vst2comp/config.hpp"

#include <windows.h>
#include <wil/resource.h>

#include <array>
#include <atomic>
#include <cstdint>

namespace vst2comp {

/// Zero-idle-CPU Win32 directory watcher that hot-reloads the sidecar JSON file
/// into an AtomicParamBank using pre-allocated buffers (no audio-thread locks or I/O).
class SidecarConfigWatcher final {
public:
    SidecarConfigWatcher() noexcept = default;

    ~SidecarConfigWatcher() noexcept {
        stop();
    }

    SidecarConfigWatcher(const SidecarConfigWatcher&) = delete;
    SidecarConfigWatcher& operator=(const SidecarConfigWatcher&) = delete;
    SidecarConfigWatcher(SidecarConfigWatcher&&) = delete;
    SidecarConfigWatcher& operator=(SidecarConfigWatcher&&) = delete;

    void start(const SidecarPathCandidates& candidates,
               AtomicParamBank* param_bank,
               std::atomic<int32_t>* current_program,
               FileStamp initial_stamp) noexcept {
        stop();

        if (param_bank == nullptr || (!candidates.has_primary && !candidates.has_fallback)) {
            return;
        }

        const bool watch_primary = candidates.has_primary && directory_exists(candidates.primary_dir.c_str());
        const bool watch_fallback = candidates.has_fallback && directory_exists(candidates.fallback_dir.c_str());
        if (!watch_primary && !watch_fallback) {
            return;
        }

        candidates_ = candidates;
        param_bank_ = param_bank;
        current_program_ = current_program;
        last_stamp_ = initial_stamp;

        stop_event_.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!stop_event_) {
            return;
        }

        thread_.reset(CreateThread(nullptr, 0, &thread_entry, this, 0, nullptr));
        if (!thread_) {
            stop_event_.reset();
            return;
        }
        (void)SetThreadPriority(thread_.get(), THREAD_PRIORITY_BELOW_NORMAL);
    }

    void stop() noexcept {
        if (stop_event_) {
            (void)SetEvent(stop_event_.get());
        }
        if (thread_) {
            (void)WaitForSingleObject(thread_.get(), INFINITE);
            thread_.reset();
        }
        stop_event_.reset();
    }

private:
    static DWORD WINAPI thread_entry(LPVOID param) noexcept {
        auto* self = static_cast<SidecarConfigWatcher*>(param);
        if (self != nullptr) {
            self->run();
        }
        return 0;
    }

    void run() noexcept {
        constexpr DWORD kNotifyFilter =
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE;

        std::array<HANDLE, 3> wait_handles{};
        wait_handles[0] = stop_event_.get();
        DWORD handle_count = 1;

        HANDLE primary_notif = INVALID_HANDLE_VALUE;
        HANDLE fallback_notif = INVALID_HANDLE_VALUE;

        if (candidates_.has_primary && directory_exists(candidates_.primary_dir.c_str())) {
            primary_notif = FindFirstChangeNotificationW(candidates_.primary_dir.c_str(), FALSE, kNotifyFilter);
            if (primary_notif != INVALID_HANDLE_VALUE) {
                wait_handles[handle_count] = primary_notif;
                ++handle_count;
            }
        }
        if (candidates_.has_fallback && directory_exists(candidates_.fallback_dir.c_str())) {
            fallback_notif = FindFirstChangeNotificationW(candidates_.fallback_dir.c_str(), FALSE, kNotifyFilter);
            if (fallback_notif != INVALID_HANDLE_VALUE) {
                wait_handles[handle_count] = fallback_notif;
                ++handle_count;
            }
        }

        if (handle_count <= 1) {
            return;
        }

        while (true) {
            const DWORD signaled = WaitForMultipleObjects(handle_count, wait_handles.data(), FALSE, INFINITE);
            if (signaled == WAIT_OBJECT_0 || signaled == WAIT_FAILED) {
                break;
            }

            const DWORD idx = signaled - WAIT_OBJECT_0;
            if (idx >= 1 && idx < handle_count) {
                // Brief debounce so editors finishing truncate+write or rename settle first
                if (WaitForSingleObject(stop_event_.get(), 40u) == WAIT_OBJECT_0) {
                    break;
                }

                try_reload();

                if (FindNextChangeNotification(wait_handles[idx]) == 0) {
                    break;
                }
            }
        }

        if (primary_notif != INVALID_HANDLE_VALUE) {
            (void)FindCloseChangeNotification(primary_notif);
        }
        if (fallback_notif != INVALID_HANDLE_VALUE) {
            (void)FindCloseChangeNotification(fallback_notif);
        }
    }

    void try_reload() noexcept {
        FileStamp current_stamp{};
        const wchar_t* active_path = select_active_config_file(candidates_, current_stamp);
        if (active_path == nullptr || !current_stamp.exists || current_stamp == last_stamp_) {
            return;
        }

        // Retry briefly if an editor still holds an exclusive write lock
        for (int attempt = 0; attempt < 4; ++attempt) {
            LoadedSidecarConfig cfg{};
            FileStamp loaded_stamp{};
            if (load_sidecar_config_from_candidates(candidates_, read_buffer_, json_ctx_, cfg, &loaded_stamp)) {
                last_stamp_ = loaded_stamp;
                if (current_program_ != nullptr) {
                    current_program_->store(static_cast<int32_t>(cfg.preset), std::memory_order_relaxed);
                }
                param_bank_->store_all(cfg.params);
                return;
            }
            if (WaitForSingleObject(stop_event_.get(), 25u) == WAIT_OBJECT_0) {
                return;
            }
        }
    }

    SidecarPathCandidates candidates_{};
    AtomicParamBank* param_bank_ = nullptr;
    std::atomic<int32_t>* current_program_ = nullptr;
    FileStamp last_stamp_{};

    wil::unique_event stop_event_{};
    wil::unique_handle thread_{};

    // Pre-allocated buffers owned by watcher (zero allocations per reload)
    ConfigReadBuffer read_buffer_{};
    glz::context json_ctx_{};
};

} // namespace vst2comp
