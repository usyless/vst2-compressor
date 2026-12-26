#include "vst2comp/editor.hpp"

#include <commctrl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace vst2comp {

namespace {

constexpr const wchar_t* kEditorWindowClass = L"Vst2CompWin32Editor";

constexpr std::array<const wchar_t*, kParamCount> kParamLabelsW{{
    L"Enabled",
    L"Threshold",
    L"Ratio",
    L"Knee",
    L"Attack",
    L"Release",
    L"Makeup Gain",
    L"Auto Makeup",
    L"RMS Window",
    L"Sidechain HPF",
    L"Mix",
    L"Output Ceiling",
},};

constexpr std::array<const wchar_t*, kParamCount> kParamUnitsW{{
    L"",
    L"dB",
    L":1",
    L"dB",
    L"ms",
    L"ms",
    L"dB",
    L"",
    L"ms",
    L"Hz",
    L"%",
    L"dB",
},};

constexpr std::array<const wchar_t*, kPresetCount + 1> kPresetNamesW{{
    L"Balanced",
    L"Quiet Listening",
    L"Voice Call",
    L"Gentle Leveler",
    L"Custom",
},};

void ascii_to_wide_buf(std::string_view ascii, std::array<wchar_t, 32>& out) noexcept {
    const size_t n = std::min(ascii.size(), out.size() - 1);
    for (size_t i = 0; i < n; ++i) {
        out[i] = static_cast<wchar_t>(static_cast<unsigned char>(ascii[i]));
    }
    out[n] = L'\0';
}

[[nodiscard]] size_t wide_to_ascii_buf(const std::array<wchar_t, 64>& wide, int wide_len,
                                       std::array<char, 64>& out) noexcept {
    if (wide_len <= 0) {
        return 0;
    }
    const size_t n = std::min(static_cast<size_t>(wide_len), out.size());
    size_t written = 0;
    for (size_t i = 0; i < n; ++i) {
        const wchar_t ch = wide[i];
        if (ch == L'\0') {
            break;
        }
        out[written] = (ch < 128) ? static_cast<char>(ch) : '?';
        ++written;
    }
    return written;
}

[[nodiscard]] int norm_to_slider_pos(float norm) noexcept {
    const float clamped = std::isfinite(norm) ? std::clamp(norm, 0.0f, 1.0f) : 0.0f;
    return static_cast<int>(std::lround(clamped * static_cast<float>(Win32Editor::kSliderMax)));
}

[[nodiscard]] float slider_pos_to_norm(int pos) noexcept {
    const int clamped = std::clamp(pos, 0, Win32Editor::kSliderMax);
    return static_cast<float>(clamped) / static_cast<float>(Win32Editor::kSliderMax);
}

void ensure_common_controls_initialized() noexcept {
    static const bool initialized = [] noexcept -> bool {
        INITCOMMONCONTROLSEX icc{};
        icc.dwSize = sizeof(icc);
        icc.dwICC = ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
        return InitCommonControlsEx(&icc) != 0;
    }();
    (void)initialized;
}

bool ensure_window_class_registered(HMODULE module_handle, WNDPROC proc) noexcept {
    WNDCLASSEXW existing{};
    existing.cbSize = sizeof(existing);
    if (GetClassInfoExW(module_handle, kEditorWindowClass, &existing) != 0) {
        return true;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = proc;
    wc.hInstance = module_handle;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(static_cast<uintptr_t>(COLOR_BTNFACE + 1));
    wc.lpszClassName = kEditorWindowClass;

    return RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

void set_control_font(HWND ctrl, HFONT font) noexcept {
    if (ctrl != nullptr && font != nullptr) {
        (void)SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
}

[[nodiscard]] HMENU control_id_to_hmenu(int id) noexcept {
    return reinterpret_cast<HMENU>(static_cast<uintptr_t>(static_cast<unsigned int>(id)));
}

} // namespace

int32_t detect_matching_preset(const AtomicParamBank& bank) noexcept {
    constexpr float kNormTolerance = 2.0e-3f;
    for (size_t p = 0; p < kPresetCount; ++p) {
        const CompressorParams& preset_params = kPresets[p].params;
        bool matches = true;
        for (size_t i = 0; i < kParamCount; ++i) {
            const auto id = static_cast<ParamId>(i);
            const float expected = plain_to_normalized(id, preset_params.get_plain(id));
            const float actual = bank.load_normalized(id);
            if (std::fabs(actual - expected) > kNormTolerance) {
                matches = false;
                break;
            }
        }
        if (matches) {
            return static_cast<int32_t>(p);
        }
    }
    return Win32Editor::kCustomPresetIndex;
}

void Win32Editor::bind(HMODULE module_handle,
                       vst2::AEffect* effect,
                       vst2::AudioMasterCallback host_callback,
                       AtomicParamBank* param_bank,
                       std::atomic<int32_t>* current_program) noexcept {
    module_handle_ = module_handle;
    effect_ = effect;
    host_callback_ = host_callback;
    param_bank_ = param_bank;
    current_program_ = current_program;
    rect_ = {.top = 0, .left = 0, .bottom = kEditorHeight, .right = kEditorWidth};
}

void Win32Editor::unregister_window_class(HMODULE module_handle) noexcept {
    if (module_handle != nullptr) {
        (void)UnregisterClassW(kEditorWindowClass, module_handle);
    }
}

bool Win32Editor::open(HWND parent_hwnd) noexcept {
    close();

    if (parent_hwnd == nullptr || param_bank_ == nullptr) {
        return false;
    }

    ensure_common_controls_initialized();

    HMODULE instance = module_handle_;
    if (instance == nullptr) {
        instance = GetModuleHandleW(nullptr);
    }
    if (!ensure_window_class_registered(instance, &Win32Editor::wnd_proc)) {
        return false;
    }

    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0) != 0) {
        owned_font_.reset(CreateFontIndirectW(&ncm.lfMessageFont));
    }
    ui_font_ = owned_font_ ? owned_font_.get() : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));

    hwnd_ = CreateWindowExW(
        WS_EX_CONTROLPARENT,
        kEditorWindowClass,
        L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        0,
        0,
        kEditorWidth,
        kEditorHeight,
        parent_hwnd,
        nullptr,
        instance,
        this);

    if (hwnd_ == nullptr) {
        owned_font_.reset();
        ui_font_ = nullptr;
        return false;
    }

    sync_from_bank(true);
    (void)SetTimer(hwnd_, kSyncTimerId, kSyncTimerMs, nullptr);
    return true;
}

void Win32Editor::close() noexcept {
    suppress_notifications_ = true;
    if (hwnd_ != nullptr) {
        const HWND wnd = hwnd_;
        hwnd_ = nullptr;
        if (IsWindow(wnd) != 0) {
            (void)KillTimer(wnd, kSyncTimerId);
            (void)DestroyWindow(wnd);
        }
    }
    clear_control_handles();
    owned_font_.reset();
    ui_font_ = nullptr;
    last_drag_notify_ms_ = 0;
    suppress_notifications_ = false;
}

void Win32Editor::idle() noexcept {
    if (!is_open() || param_bank_ == nullptr) {
        return;
    }
    const uint32_t rev = param_bank_->revision();
    if (rev != synced_revision_) {
        sync_from_bank(false);
    }
}

void Win32Editor::clear_control_handles() noexcept {
    preset_combo_ = nullptr;
    check_controls_.fill(nullptr);
    slider_controls_.fill(nullptr);
    edit_controls_.fill(nullptr);
}

void Win32Editor::create_controls(HWND hwnd) noexcept {
    HMODULE instance = module_handle_;
    if (instance == nullptr) {
        instance = GetModuleHandleW(nullptr);
    }

    constexpr int kMargin = 12;
    constexpr int kLabelW = 108;
    constexpr int kGap = 6;
    constexpr int kSliderX = kMargin + kLabelW + kGap; // 126
    constexpr int kSliderW = 216;
    constexpr int kEditX = kSliderX + kSliderW + 8;    // 350
    constexpr int kEditW = 64;
    constexpr int kUnitX = kEditX + kEditW + 6;        // 420
    constexpr int kUnitW = 28;
    constexpr int kRowH = 28;

    int y = kMargin;

    // Row 0: Preset label + dropdown
    const HWND preset_label = CreateWindowExW(
        0, L"STATIC", L"Preset:",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        kMargin, y, kLabelW, 24,
        hwnd, nullptr, instance, nullptr);
    set_control_font(preset_label, ui_font_);

    preset_combo_ = CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
        kSliderX, y, kSliderW + 8 + kEditW, 180,
        hwnd, control_id_to_hmenu(kIdPresetCombo), instance, nullptr);
    set_control_font(preset_combo_, ui_font_);

    for (const wchar_t* name : kPresetNamesW) {
        (void)SendMessageW(preset_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
    }

    y += 32;

    // Row 1: Boolean checkboxes (Enabled & Auto Makeup)
    const auto create_checkbox = [&](ParamId id, int x, int w) noexcept {
        const auto idx = static_cast<size_t>(id);
        const HWND cb = CreateWindowExW(
            0, L"BUTTON", kParamLabelsW[idx],
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            x, y, w, 22,
            hwnd, control_id_to_hmenu(kIdCheckBase + static_cast<int>(idx)), instance, nullptr);
        set_control_font(cb, ui_font_);
        check_controls_[idx] = cb;
    };
    create_checkbox(ParamId::Enabled, kSliderX, 100);
    create_checkbox(ParamId::AutoMakeup, kSliderX + 112, 130);

    y += 28;

    // Horizontal etched divider
    (void)CreateWindowExW(
        0, L"STATIC", L"",
        WS_CHILD | WS_VISIBLE | SS_ETCHEDHORZ,
        kMargin, y, kEditorWidth - (2 * kMargin), 2,
        hwnd, nullptr, instance, nullptr);

    y += 10;

    // Rows 2..11: All numeric parameters (Label + Trackbar Slider + Number Edit + Unit)
    for (size_t i = 0; i < kParamCount; ++i) {
        const auto id = static_cast<ParamId>(i);
        if (kParamSpecs[i].is_bool) {
            continue;
        }

        const HWND label = CreateWindowExW(
            0, L"STATIC", kParamLabelsW[i],
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
            kMargin, y + 2, kLabelW, 22,
            hwnd, nullptr, instance, nullptr);
        set_control_font(label, ui_font_);

        const HWND slider = CreateWindowExW(
            0, TRACKBAR_CLASSW, L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
            kSliderX, y, kSliderW, 24,
            hwnd, control_id_to_hmenu(kIdSliderBase + static_cast<int>(i)), instance, nullptr);
        (void)SendMessageW(slider, TBM_SETRANGEMIN, FALSE, 0);
        (void)SendMessageW(slider, TBM_SETRANGEMAX, TRUE, kSliderMax);
        (void)SendMessageW(slider, TBM_SETPAGESIZE, 0, 50);
        (void)SendMessageW(slider, TBM_SETLINESIZE, 0, 10);
        slider_controls_[i] = slider;

        const HWND edit = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_RIGHT,
            kEditX, y + 2, kEditW, 22,
            hwnd, control_id_to_hmenu(kIdEditBase + static_cast<int>(i)), instance, nullptr);
        set_control_font(edit, ui_font_);
        (void)SendMessageW(edit, EM_SETLIMITTEXT, 16, 0);
        (void)SetWindowSubclass(edit, &Win32Editor::edit_subclass_proc, static_cast<UINT_PTR>(id),
                                reinterpret_cast<DWORD_PTR>(this));
        edit_controls_[i] = edit;

        const HWND unit = CreateWindowExW(
            0, L"STATIC", kParamUnitsW[i],
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
            kUnitX, y + 2, kUnitW, 22,
            hwnd, nullptr, instance, nullptr);
        set_control_font(unit, ui_font_);

        y += kRowH;
    }
}

void Win32Editor::sync_from_bank(bool force_edit_text) noexcept {
    if (param_bank_ == nullptr) {
        return;
    }
    suppress_notifications_ = true;
    const uint32_t rev = param_bank_->revision();
    for (size_t i = 0; i < kParamCount; ++i) {
        const auto id = static_cast<ParamId>(i);
        const float norm = param_bank_->load_normalized(id);
        update_param_controls(id, norm, force_edit_text);
    }
    update_preset_combo();
    synced_revision_ = rev;
    suppress_notifications_ = false;
}

void Win32Editor::update_param_controls(ParamId id, float norm, bool update_edit_text) noexcept {
    const auto idx = static_cast<size_t>(id);
    if (idx >= kParamCount) {
        return;
    }

    if (kParamSpecs[idx].is_bool) {
        if (check_controls_[idx] != nullptr) {
            const WPARAM state = (norm >= 0.5f) ? BST_CHECKED : BST_UNCHECKED;
            (void)SendMessageW(check_controls_[idx], BM_SETCHECK, state, 0);
        }
        return;
    }

    if (slider_controls_[idx] != nullptr) {
        const int target_pos = norm_to_slider_pos(norm);
        const auto current_pos = static_cast<int>(SendMessageW(slider_controls_[idx], TBM_GETPOS, 0, 0));
        if (current_pos != target_pos) {
            (void)SendMessageW(slider_controls_[idx], TBM_SETPOS, TRUE, target_pos);
        }
    }

    if (edit_controls_[idx] != nullptr) {
        const bool has_focus = (GetFocus() == edit_controls_[idx]);
        if (update_edit_text || !has_focus) {
            const auto disp = format_param_display(id, norm);
            std::array<wchar_t, 32> wbuf{};
            ascii_to_wide_buf(disp.view(), wbuf);
            (void)SetWindowTextW(edit_controls_[idx], wbuf.data());
        }
    }
}

void Win32Editor::update_preset_combo() noexcept {
    if (preset_combo_ == nullptr || param_bank_ == nullptr) {
        return;
    }
    const int32_t matched = detect_matching_preset(*param_bank_);
    const auto current = static_cast<int32_t>(SendMessageW(preset_combo_, CB_GETCURSEL, 0, 0));
    if (current != matched) {
        (void)SendMessageW(preset_combo_, CB_SETCURSEL, static_cast<WPARAM>(matched), 0);
    }
}

void Win32Editor::on_preset_selected() noexcept {
    if (preset_combo_ == nullptr || param_bank_ == nullptr) {
        return;
    }
    const auto sel = static_cast<int32_t>(SendMessageW(preset_combo_, CB_GETCURSEL, 0, 0));
    if (sel < 0 || std::cmp_greater_equal(sel, kPresetCount)) {
        suppress_notifications_ = true;
        update_preset_combo();
        suppress_notifications_ = false;
        return;
    }

    std::array<float, kParamCount> prev_norms{};
    for (size_t i = 0; i < kParamCount; ++i) {
        prev_norms[i] = param_bank_->load_normalized(static_cast<ParamId>(i));
    }

    if (current_program_ != nullptr) {
        current_program_->store(sel, std::memory_order_relaxed);
    }
    const CompressorParams& preset_params = kPresets[static_cast<size_t>(sel)].params;
    param_bank_->store_all(preset_params);
    sync_from_bank(true);

    bool notified_any = false;
    for (size_t i = 0; i < kParamCount; ++i) {
        const auto id = static_cast<ParamId>(i);
        const float next_norm = param_bank_->load_normalized(id);
        if (std::fabs(next_norm - prev_norms[i]) > 1.0e-6f) {
            notify_host_automate(id, next_norm);
            notified_any = true;
        }
    }
    if (!notified_any) {
        notify_host_automate(ParamId::ThresholdDb, param_bank_->load_normalized(ParamId::ThresholdDb));
    }
}

void Win32Editor::on_checkbox_clicked(ParamId id) noexcept {
    const auto idx = static_cast<size_t>(id);
    if (idx >= kParamCount || check_controls_[idx] == nullptr || param_bank_ == nullptr) {
        return;
    }
    const bool checked = (SendMessageW(check_controls_[idx], BM_GETCHECK, 0, 0) == BST_CHECKED);
    const float norm = checked ? 1.0f : 0.0f;

    param_bank_->store_normalized(id, norm);
    synced_revision_ = param_bank_->revision();

    suppress_notifications_ = true;
    update_preset_combo();
    suppress_notifications_ = false;

    notify_host_automate(id, norm);
}

void Win32Editor::on_slider_changed(HWND slider_hwnd, UINT scroll_code) noexcept {
    if (slider_hwnd == nullptr || param_bank_ == nullptr) {
        return;
    }

    size_t found_idx = kParamCount;
    for (size_t i = 0; i < kParamCount; ++i) {
        if (slider_controls_[i] == slider_hwnd) {
            found_idx = i;
            break;
        }
    }
    if (found_idx >= kParamCount) {
        return;
    }

    const auto id = static_cast<ParamId>(found_idx);
    const auto pos = static_cast<int>(SendMessageW(slider_hwnd, TBM_GETPOS, 0, 0));
    const float norm = slider_pos_to_norm(pos);

    param_bank_->store_normalized(id, norm);
    synced_revision_ = param_bank_->revision();

    suppress_notifications_ = true;
    update_param_controls(id, norm, true);
    update_preset_combo();
    suppress_notifications_ = false;

    if (scroll_code == TB_THUMBTRACK) {
        const ULONGLONG now = GetTickCount64();
        if (now - last_drag_notify_ms_ >= kDragAutomateIntervalMs) {
            last_drag_notify_ms_ = now;
            notify_host_automate(id, norm);
        }
    } else {
        last_drag_notify_ms_ = GetTickCount64();
        notify_host_automate(id, norm);
    }
}

void Win32Editor::on_edit_committed(ParamId id, bool select_all_after) noexcept {
    const auto idx = static_cast<size_t>(id);
    if (idx >= kParamCount || edit_controls_[idx] == nullptr || param_bank_ == nullptr) {
        return;
    }

    std::array<wchar_t, 64> wbuf{};
    const int len = GetWindowTextW(edit_controls_[idx], wbuf.data(), static_cast<int>(wbuf.size()));
    std::array<char, 64> abuf{};
    const size_t ascii_len = wide_to_ascii_buf(wbuf, len, abuf);
    std::string_view text{abuf.data(), ascii_len};
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }

    const auto current_disp = format_param_display(id, param_bank_->load_normalized(id));
    if (text == current_disp.view()) {
        if (select_all_after && edit_controls_[idx] != nullptr) {
            (void)SendMessageW(edit_controls_[idx], EM_SETSEL, 0, -1);
        }
        return;
    }

    float plain = 0.0f;
    if (parse_param_number(id, text, plain)) {
        const float norm = plain_to_normalized(id, plain);
        param_bank_->store_normalized(id, norm);
        synced_revision_ = param_bank_->revision();

        suppress_notifications_ = true;
        update_param_controls(id, norm, true);
        update_preset_combo();
        suppress_notifications_ = false;

        notify_host_automate(id, norm);
    } else {
        on_edit_reverted(id);
    }

    if (select_all_after && edit_controls_[idx] != nullptr) {
        (void)SendMessageW(edit_controls_[idx], EM_SETSEL, 0, -1);
    }
}

void Win32Editor::on_edit_reverted(ParamId id) noexcept {
    const auto idx = static_cast<size_t>(id);
    if (idx >= kParamCount || edit_controls_[idx] == nullptr || param_bank_ == nullptr) {
        return;
    }
    const float norm = param_bank_->load_normalized(id);
    suppress_notifications_ = true;
    update_param_controls(id, norm, true);
    suppress_notifications_ = false;
}

void Win32Editor::notify_host_automate(ParamId id, float norm) noexcept {
    if (host_callback_ != nullptr && effect_ != nullptr) {
        (void)host_callback_(effect_, static_cast<int32_t>(vst2::HostOpcode::Automate),
                             static_cast<int32_t>(id), 0, nullptr, norm);
    }
}

LRESULT Win32Editor::handle_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    switch (msg) {
        case WM_CREATE:
            create_controls(hwnd);
            return 0;

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            const HDC hdc = reinterpret_cast<HDC>(wparam);
            (void)SetBkMode(hdc, TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }

        case WM_HSCROLL:
            if (!suppress_notifications_) {
                on_slider_changed(reinterpret_cast<HWND>(lparam), static_cast<UINT>(LOWORD(wparam)));
            }
            return 0;

        case WM_COMMAND: {
            if (suppress_notifications_) {
                return 0;
            }
            const int ctrl_id = static_cast<int>(LOWORD(wparam));
            const UINT code = static_cast<UINT>(HIWORD(wparam));

            if (ctrl_id == kIdPresetCombo && code == CBN_SELCHANGE) {
                on_preset_selected();
                return 0;
            }
            if (code == BN_CLICKED && ctrl_id >= kIdCheckBase &&
                ctrl_id < kIdCheckBase + static_cast<int>(kParamCount)) {
                on_checkbox_clicked(static_cast<ParamId>(ctrl_id - kIdCheckBase));
                return 0;
            }
            if (code == EN_KILLFOCUS && ctrl_id >= kIdEditBase &&
                ctrl_id < kIdEditBase + static_cast<int>(kParamCount)) {
                on_edit_committed(static_cast<ParamId>(ctrl_id - kIdEditBase), false);
                return 0;
            }
            break;
        }

        case WM_TIMER:
            if (wparam == kSyncTimerId) {
                idle();
                return 0;
            }
            break;

        case WM_DESTROY:
            (void)KillTimer(hwnd, kSyncTimerId);
            return 0;

        case WM_NCDESTROY:
            hwnd_ = nullptr;
            clear_control_handles();
            (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            break;

        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT CALLBACK Win32Editor::wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        if (cs != nullptr) {
            (void)SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    auto* self = reinterpret_cast<Win32Editor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self != nullptr) {
        return self->handle_message(hwnd, msg, wparam, lparam);
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT CALLBACK Win32Editor::edit_subclass_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam,
                                                 UINT_PTR subclass_id, DWORD_PTR ref_data) noexcept {
    if (msg == WM_NCDESTROY) {
        (void)RemoveWindowSubclass(hwnd, &Win32Editor::edit_subclass_proc, subclass_id);
        return DefSubclassProc(hwnd, msg, wparam, lparam);
    }

    auto* self = reinterpret_cast<Win32Editor*>(ref_data);
    if (self != nullptr) {
        if (msg == WM_GETDLGCODE && lparam != 0) {
            const auto* msg_ptr = reinterpret_cast<const MSG*>(lparam);
            if (msg_ptr->message == WM_KEYDOWN &&
                (msg_ptr->wParam == VK_RETURN || msg_ptr->wParam == VK_ESCAPE)) {
                return DLGC_WANTALLKEYS;
            }
        }
        if (msg == WM_KEYDOWN) {
            if (wparam == VK_RETURN) {
                self->on_edit_committed(static_cast<ParamId>(subclass_id), true);
                return 0;
            }
            if (wparam == VK_ESCAPE) {
                self->on_edit_reverted(static_cast<ParamId>(subclass_id));
                return 0;
            }
        }
        if (msg == WM_CHAR && (wparam == VK_RETURN || wparam == VK_ESCAPE)) {
            return 0;
        }
    }
    return DefSubclassProc(hwnd, msg, wparam, lparam);
}

} // namespace vst2comp
