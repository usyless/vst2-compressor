#pragma once

#include "vst2comp/params.hpp"
#include "vst2comp/vst2_abi.hpp"

#include <windows.h>
#include <wil/resource.h>

#include <array>
#include <atomic>
#include <cstdint>

namespace vst2comp {

/// Returns the matching preset index (0..kPresetCount-1), or kPresetCount ("Custom") if modified.
[[nodiscard]] int32_t detect_matching_preset(const AtomicParamBank& bank) noexcept;

/// Minimal native Win32 VST2 editor GUI: preset dropdown, boolean checkboxes, sliders + number inputs.
/// Lazily created on effEditOpen and destroyed on effEditClose (zero overhead for headless/audiodg instances).
class Win32Editor final {
public:
    static constexpr int16_t kEditorWidth = 460;
    static constexpr int16_t kEditorHeight = 382;
    static constexpr int kSliderMax = 1000;
    static constexpr int32_t kCustomPresetIndex = static_cast<int32_t>(kPresetCount);

    // Stable Win32 control IDs
    static constexpr int kIdPresetCombo = 100;
    static constexpr int kIdCheckBase = 200;
    static constexpr int kIdSliderBase = 300;
    static constexpr int kIdEditBase = 400;

    Win32Editor() noexcept = default;
    ~Win32Editor() noexcept {
        close();
    }

    Win32Editor(const Win32Editor&) = delete;
    Win32Editor& operator=(const Win32Editor&) = delete;
    Win32Editor(Win32Editor&&) = delete;
    Win32Editor& operator=(Win32Editor&&) = delete;

    void bind(HMODULE module_handle,
              vst2::AEffect* effect,
              vst2::AudioMasterCallback host_callback,
              AtomicParamBank* param_bank,
              std::atomic<int32_t>* current_program) noexcept;

    [[nodiscard]] vst2::VstRect* rect() noexcept {
        return &rect_;
    }

    bool open(HWND parent_hwnd) noexcept;
    void close() noexcept;
    void idle() noexcept;

    [[nodiscard]] bool is_open() const noexcept {
        return hwnd_ != nullptr && IsWindow(hwnd_) != 0;
    }

    [[nodiscard]] HWND window_handle() const noexcept {
        return hwnd_;
    }

    /// Unregisters the Win32 editor window class on explicit DLL_PROCESS_DETACH.
    static void unregister_window_class(HMODULE module_handle) noexcept;

private:
    static constexpr UINT_PTR kSyncTimerId = 1;
    static constexpr UINT kSyncTimerMs = 100;
    static constexpr ULONGLONG kDragAutomateIntervalMs = 50;

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;
    static LRESULT CALLBACK edit_subclass_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam,
                                               UINT_PTR subclass_id, DWORD_PTR ref_data) noexcept;

    LRESULT handle_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;
    void create_controls(HWND hwnd) noexcept;
    void clear_control_handles() noexcept;
    void sync_from_bank(bool force_edit_text) noexcept;
    void update_param_controls(ParamId id, float norm, bool update_edit_text) noexcept;
    void update_preset_combo() noexcept;

    void on_preset_selected() noexcept;
    void on_checkbox_clicked(ParamId id) noexcept;
    void on_slider_changed(HWND slider_hwnd, UINT scroll_code) noexcept;
    void on_edit_committed(ParamId id, bool select_all_after) noexcept;
    void on_edit_reverted(ParamId id) noexcept;

    void notify_host_automate(ParamId id, float norm) noexcept;

    HMODULE module_handle_ = nullptr;
    vst2::AEffect* effect_ = nullptr;
    vst2::AudioMasterCallback host_callback_ = nullptr;
    AtomicParamBank* param_bank_ = nullptr;
    std::atomic<int32_t>* current_program_ = nullptr;

    vst2::VstRect rect_{.top = 0, .left = 0, .bottom = kEditorHeight, .right = kEditorWidth};
    HWND hwnd_ = nullptr;
    wil::unique_hfont owned_font_{};
    HFONT ui_font_ = nullptr;

    HWND preset_combo_ = nullptr;
    std::array<HWND, kParamCount> check_controls_{};
    std::array<HWND, kParamCount> slider_controls_{};
    std::array<HWND, kParamCount> edit_controls_{};

    uint32_t synced_revision_ = 0;
    ULONGLONG last_drag_notify_ms_ = 0;
    bool suppress_notifications_ = false;
};

} // namespace vst2comp
