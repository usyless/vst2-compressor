#include "check.hpp"
#include "vst2comp/config.hpp"
#include "vst2comp/editor.hpp"
#include "vst2comp/fast_math.hpp"
#include "vst2comp/params.hpp"
#include "vst2comp/vst2_abi.hpp"

#include <windows.h>
#include <commctrl.h>
#include <wil/resource.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <numbers>
#include <string_view>
#include <utility>

#include <usylibpp/windows/fs.hpp>

namespace {

using namespace vst2comp;
using namespace vst2comp::vst2;

using VstMainFn = AEffect* (*)(AudioMasterCallback);

std::atomic<int32_t>& automate_call_count() noexcept {
    static std::atomic<int32_t> count{0};
    return count;
}

std::atomic<int32_t>& last_automated_index() noexcept {
    static std::atomic<int32_t> idx{-1};
    return idx;
}

intptr_t test_host_callback(AEffect* /*effect*/, int32_t opcode, int32_t index,
                            intptr_t /*value*/, void* /*ptr*/, float /*opt*/) noexcept {
    if (opcode == static_cast<int32_t>(HostOpcode::Version)) {
        return kVstVersion2400;
    }
    if (opcode == static_cast<int32_t>(HostOpcode::WillReplaceOrAccumulate)) {
        return 1;
    }
    if (opcode == static_cast<int32_t>(HostOpcode::Automate)) {
        last_automated_index().store(index, std::memory_order_relaxed);
        automate_call_count().fetch_add(1, std::memory_order_relaxed);
        return 1;
    }
    return 0;
}

float rms_amplitude(const std::array<float, 480>& buf) noexcept {
    double sum = 0.0;
    for (const float s : buf) {
        sum += static_cast<double>(s) * static_cast<double>(s);
    }
    return static_cast<float>(std::sqrt(sum / static_cast<double>(buf.size())));
}

void fill_sine(std::array<float, 480>& buf, float amp, int64_t start_sample) noexcept {
    constexpr float kW = 2.0f * std::numbers::pi_v<float> * 440.0f / 48000.0f;
    for (size_t i = 0; i < buf.size(); ++i) {
        buf[i] = amp * std::sin(kW * static_cast<float>(start_sample + static_cast<int64_t>(i)));
    }
}

} // namespace

int main() {
    try {
        const std::filesystem::path src_dll{VST2COMP_DLL_PATH};
        CHECK(std::filesystem::exists(src_dll));

        // Stage an isolated copy of the DLL in a temp directory so we can test sidecar JSON & hot-reload cleanly
        const std::filesystem::path temp_root =
            std::filesystem::temp_directory_path() / L"vst2comp_host_test";
        std::error_code ec{};
        (void)std::filesystem::remove_all(temp_root, ec);
        (void)std::filesystem::create_directories(temp_root, ec);

        const std::filesystem::path test_dll = temp_root / L"vst2-compressor-test.dll";
        const std::filesystem::path test_json = temp_root / L"vst2-compressor-test.json";
        (void)std::filesystem::copy_file(src_dll, test_dll, std::filesystem::copy_options::overwrite_existing, ec);
        CHECK(!ec);

        // Initial sidecar config: voice_call preset with hot_reload enabled
        CHECK(usylibpp::windows::fs::write_file_bytes(
            test_json.c_str(),
            R"({"preset":"voice_call","hot_reload":true,"auto_makeup":true})"));

        {
            const wil::unique_hmodule mod{LoadLibraryW(test_dll.c_str())};
            CHECK(mod != nullptr);

            const auto entry = reinterpret_cast<VstMainFn>(GetProcAddress(mod.get(), "VSTPluginMain"));
            CHECK(entry != nullptr);

            // 1. Instantiate plugin like Equalizer APO's VSTPluginInstance::initialize()
            AEffect* fx = entry(&test_host_callback);
            CHECK(fx != nullptr);
            CHECK(fx->magic == kEffectMagic);
            CHECK(fx->numInputs == 2);
            CHECK(fx->numOutputs == 2);
            const auto flags_u = static_cast<uint32_t>(fx->flags);
            CHECK((flags_u & static_cast<uint32_t>(kEffFlagsCanReplacing)) != 0u);
            CHECK((flags_u & static_cast<uint32_t>(kEffFlagsHasEditor)) != 0u);
            CHECK((flags_u & static_cast<uint32_t>(kEffFlagsProgramChunks)) == 0u);
            CHECK(fx->initialDelay == 0);
            CHECK(std::cmp_equal(fx->numParams, kParamCount));
            CHECK(std::cmp_equal(fx->numPrograms, kPresetCount));

            fx->dispatcher(fx, static_cast<int32_t>(EffOpcode::Open), 0, 0, nullptr, 0.0f);

            // Verify metadata & sidecar initial load (Voice Call preset: threshold = -28 dB)
            std::array<char, 64> name_buf{};
            fx->dispatcher(fx, static_cast<int32_t>(EffOpcode::GetEffectName), 0, 0, name_buf.data(), 0.0f);
            CHECK(std::string_view{name_buf.data()} == "usy Compressor");

            const float loaded_thresh_norm =
                fx->getParameter(fx, static_cast<int32_t>(ParamId::ThresholdDb));
            const float loaded_thresh_db = normalized_to_plain(ParamId::ThresholdDb, loaded_thresh_norm);
            CHECK(std::fabs(loaded_thresh_db - (-28.0f)) < 0.05f);

            // 2. Verify parameter number parsing helpers
            {
                float parsed = 0.0f;
                CHECK(parse_param_number(ParamId::ThresholdDb, " -18.5 ", parsed));
                CHECK(std::fabs(parsed - (-18.5f)) < 1e-4f);
                CHECK(parse_param_number(ParamId::Mix, "50.0", parsed));
                CHECK(std::fabs(parsed - 0.5f) < 1e-4f);
                CHECK(parse_param_number(ParamId::ThresholdDb, "-999", parsed));
                CHECK(std::fabs(parsed - (-60.0f)) < 1e-4f);
                CHECK(!parse_param_number(ParamId::Ratio, "not_a_number", parsed));
                CHECK(!parse_param_number(ParamId::Ratio, "   ", parsed));
            }

            // 2b. Verify Win32 VST2 editor GUI lifecycle, presets, sliders, number inputs, and checkboxes
            {
                VstRect* rect = nullptr;
                const intptr_t rect_res = fx->dispatcher(fx, static_cast<int32_t>(EffOpcode::EditGetRect),
                                                         0, 0, static_cast<void*>(&rect), 0.0f);
                CHECK(rect_res == 1);
                CHECK(rect != nullptr);
                CHECK(rect->right - rect->left == Win32Editor::kEditorWidth);
                CHECK(rect->bottom - rect->top == Win32Editor::kEditorHeight);

                const HWND host_hwnd = CreateWindowExW(
                    0, L"STATIC", L"TestHost", WS_POPUP,
                    0, 0, 500, 500, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
                CHECK(host_hwnd != nullptr);

                const intptr_t open_res = fx->dispatcher(
                    fx, static_cast<int32_t>(EffOpcode::EditOpen), 0, 0, host_hwnd, 0.0f);
                CHECK(open_res == 1);

                const HWND editor_hwnd = GetWindow(host_hwnd, GW_CHILD);
                CHECK(editor_hwnd != nullptr);

                const HWND preset_combo = GetDlgItem(editor_hwnd, Win32Editor::kIdPresetCombo);
                const HWND enabled_cb =
                    GetDlgItem(editor_hwnd, Win32Editor::kIdCheckBase + static_cast<int>(ParamId::Enabled));
                const HWND auto_makeup_cb =
                    GetDlgItem(editor_hwnd, Win32Editor::kIdCheckBase + static_cast<int>(ParamId::AutoMakeup));
                const HWND thresh_slider =
                    GetDlgItem(editor_hwnd, Win32Editor::kIdSliderBase + static_cast<int>(ParamId::ThresholdDb));
                const HWND thresh_edit =
                    GetDlgItem(editor_hwnd, Win32Editor::kIdEditBase + static_cast<int>(ParamId::ThresholdDb));
                const HWND ratio_edit =
                    GetDlgItem(editor_hwnd, Win32Editor::kIdEditBase + static_cast<int>(ParamId::Ratio));
                const HWND mix_slider =
                    GetDlgItem(editor_hwnd, Win32Editor::kIdSliderBase + static_cast<int>(ParamId::Mix));
                const HWND mix_edit =
                    GetDlgItem(editor_hwnd, Win32Editor::kIdEditBase + static_cast<int>(ParamId::Mix));
                CHECK(preset_combo != nullptr);
                CHECK(enabled_cb != nullptr);
                CHECK(auto_makeup_cb != nullptr);
                CHECK(thresh_slider != nullptr);
                CHECK(thresh_edit != nullptr);
                CHECK(ratio_edit != nullptr);
                CHECK(mix_slider != nullptr);
                CHECK(mix_edit != nullptr);

                // Initial sidecar preset is Voice Call (index 2)
                CHECK(SendMessageW(preset_combo, CB_GETCURSEL, 0, 0) == static_cast<LRESULT>(PresetId::VoiceCall));
                CHECK(SendMessageW(enabled_cb, BM_GETCHECK, 0, 0) == BST_CHECKED);
                CHECK(SendMessageW(auto_makeup_cb, BM_GETCHECK, 0, 0) == BST_CHECKED);

                // Select Quiet Listening preset (index 1: Threshold = -32 dB)
                automate_call_count().store(0, std::memory_order_relaxed);
                (void)SendMessageW(preset_combo, CB_SETCURSEL, static_cast<WPARAM>(PresetId::QuietListening), 0);
                (void)SendMessageW(editor_hwnd, WM_COMMAND,
                                   MAKEWPARAM(Win32Editor::kIdPresetCombo, CBN_SELCHANGE),
                                   reinterpret_cast<LPARAM>(preset_combo));
                const float ql_thresh = normalized_to_plain(
                    ParamId::ThresholdDb, fx->getParameter(fx, static_cast<int32_t>(ParamId::ThresholdDb)));
                CHECK(std::fabs(ql_thresh - (-32.0f)) < 0.05f);
                CHECK(automate_call_count().load(std::memory_order_relaxed) > 0);

                // Drag Threshold slider to 500 (-30.0 dB) -> updates param, edit box, and switches preset to Custom
                (void)SendMessageW(thresh_slider, TBM_SETPOS, TRUE, 500);
                (void)SendMessageW(editor_hwnd, WM_HSCROLL, MAKEWPARAM(TB_THUMBPOSITION, 500),
                                   reinterpret_cast<LPARAM>(thresh_slider));
                const float slider_thresh = normalized_to_plain(
                    ParamId::ThresholdDb, fx->getParameter(fx, static_cast<int32_t>(ParamId::ThresholdDb)));
                CHECK(std::fabs(slider_thresh - (-30.0f)) < 0.05f);
                std::array<wchar_t, 32> text_buf{};
                (void)GetWindowTextW(thresh_edit, text_buf.data(), static_cast<int>(text_buf.size()));
                CHECK(std::wstring_view{text_buf.data()} == L"-30.0");
                CHECK(SendMessageW(preset_combo, CB_GETCURSEL, 0, 0) == Win32Editor::kCustomPresetIndex);

                // Type Ratio "8.0" and press Enter in the subclassed EDIT control
                (void)SetWindowTextW(ratio_edit, L"8.0");
                (void)SendMessageW(ratio_edit, WM_KEYDOWN, VK_RETURN, 0);
                const float edited_ratio = normalized_to_plain(
                    ParamId::Ratio, fx->getParameter(fx, static_cast<int32_t>(ParamId::Ratio)));
                CHECK(std::fabs(edited_ratio - 8.0f) < 0.05f);

                // Invalid text reverts cleanly without corrupting the Ratio parameter
                (void)SetWindowTextW(ratio_edit, L"oops");
                (void)SendMessageW(editor_hwnd, WM_COMMAND,
                                   MAKEWPARAM(Win32Editor::kIdEditBase + static_cast<int>(ParamId::Ratio),
                                              EN_KILLFOCUS),
                                   reinterpret_cast<LPARAM>(ratio_edit));
                (void)GetWindowTextW(ratio_edit, text_buf.data(), static_cast<int>(text_buf.size()));
                CHECK(std::wstring_view{text_buf.data()} == L"8.0");

                // Type Mix "50.0" (%) and blur -> 0.5 plain and slider at 500
                (void)SetWindowTextW(mix_edit, L"50.0");
                (void)SendMessageW(editor_hwnd, WM_COMMAND,
                                   MAKEWPARAM(Win32Editor::kIdEditBase + static_cast<int>(ParamId::Mix),
                                              EN_KILLFOCUS),
                                   reinterpret_cast<LPARAM>(mix_edit));
                CHECK(std::fabs(fx->getParameter(fx, static_cast<int32_t>(ParamId::Mix)) - 0.5f) < 1e-3f);
                CHECK(SendMessageW(mix_slider, TBM_GETPOS, 0, 0) == 500);

                // Toggle AutoMakeup checkbox off
                (void)SendMessageW(auto_makeup_cb, BM_SETCHECK, BST_UNCHECKED, 0);
                (void)SendMessageW(editor_hwnd, WM_COMMAND,
                                   MAKEWPARAM(Win32Editor::kIdCheckBase + static_cast<int>(ParamId::AutoMakeup),
                                              BN_CLICKED),
                                   reinterpret_cast<LPARAM>(auto_makeup_cb));
                CHECK(fx->getParameter(fx, static_cast<int32_t>(ParamId::AutoMakeup)) < 0.5f);

                // External setParameter + effEditIdle syncs GUI controls back from the parameter bank
                fx->setParameter(fx, static_cast<int32_t>(ParamId::ThresholdDb), 0.25f);
                fx->dispatcher(fx, static_cast<int32_t>(EffOpcode::EditIdle), 0, 0, nullptr, 0.0f);
                CHECK(SendMessageW(thresh_slider, TBM_GETPOS, 0, 0) == 250);
                (void)GetWindowTextW(thresh_edit, text_buf.data(), static_cast<int>(text_buf.size()));
                CHECK(std::wstring_view{text_buf.data()} == L"-45.0");

                // Restore Voice Call preset via GUI before audio tests below
                (void)SendMessageW(preset_combo, CB_SETCURSEL, static_cast<WPARAM>(PresetId::VoiceCall), 0);
                (void)SendMessageW(editor_hwnd, WM_COMMAND,
                                   MAKEWPARAM(Win32Editor::kIdPresetCombo, CBN_SELCHANGE),
                                   reinterpret_cast<LPARAM>(preset_combo));

                // Close editor cleanly
                fx->dispatcher(fx, static_cast<int32_t>(EffOpcode::EditClose), 0, 0, nullptr, 0.0f);
                CHECK(GetWindow(host_hwnd, GW_CHILD) == nullptr);
                (void)DestroyWindow(host_hwnd);
            }

            // 3. Verify Equalizer APO parameter discovery + processing flow
            fx->dispatcher(fx, static_cast<int32_t>(EffOpcode::SetSampleRate), 0, 0, nullptr, 48000.0f);
            fx->dispatcher(fx, static_cast<int32_t>(EffOpcode::SetBlockSize), 0, 480, nullptr, 0.0f);
            fx->dispatcher(fx, static_cast<int32_t>(EffOpcode::MainsChanged), 0, 1, nullptr, 0.0f);
            fx->dispatcher(fx, static_cast<int32_t>(EffOpcode::StartProcess), 0, 0, nullptr, 0.0f);

            std::array<float, 480> in_l{};
            std::array<float, 480> in_r{};
            std::array<float, 480> out_l{};
            std::array<float, 480> out_r{};
            std::array<float*, 2> in_ptrs{in_l.data(), in_r.data()};
            std::array<float*, 2> out_ptrs{out_l.data(), out_r.data()};

            // Process a quiet voice (-36 dBFS): voice_call auto-makeup boosts it significantly!
            const float quiet_amp = std::numbers::sqrt2_v<float> * dsp::db_to_linear(-36.0f);
            for (int b = 0; b < 30; ++b) {
                fill_sine(in_l, quiet_amp, static_cast<int64_t>(b) * 480);
                in_r = in_l;
                fx->processReplacing(fx, in_ptrs.data(), out_ptrs.data(), 480);
            }
            const float boosted_rms = rms_amplitude(out_l);
            const float dry_rms = rms_amplitude(in_l);
            CHECK(boosted_rms > dry_rms * 2.0f);

            // 4. Test live sidecar JSON hot-reload: set "enabled": false while running!
            CHECK(usylibpp::windows::fs::write_file_bytes(
                test_json.c_str(),
                R"({"preset":"voice_call","hot_reload":true,"enabled":false})"));

            bool reloaded = false;
            for (int wait_step = 0; wait_step < 40; ++wait_step) {
                Sleep(25u);
                if (fx->getParameter(fx, static_cast<int32_t>(ParamId::Enabled)) < 0.5f) {
                    reloaded = true;
                    break;
                }
            }
            CHECK(reloaded);

            // After bypass smoothing settles (~15 ms -> 15 blocks = 150 ms), output matches dry input
            for (int b = 0; b < 20; ++b) {
                fill_sine(in_l, quiet_amp, static_cast<int64_t>(b) * 480);
                in_r = in_l;
                fx->processReplacing(fx, in_ptrs.data(), out_ptrs.data(), 480);
            }
            const float bypassed_rms = rms_amplitude(out_l);
            CHECK(std::fabs(bypassed_rms - dry_rms) < 1e-4f);

            // 5. Verify multi-instance pool (like Equalizer APO 7.1 surround = 4 stereo instances)
            std::array<AEffect*, 3> extra{};
            for (auto*& e : extra) {
                e = entry(&test_host_callback);
                CHECK(e != nullptr);
                e->dispatcher(e, static_cast<int32_t>(EffOpcode::Open), 0, 0, nullptr, 0.0f);
            }
            for (auto* e : extra) {
                e->dispatcher(e, static_cast<int32_t>(EffOpcode::Close), 0, 0, nullptr, 0.0f);
            }

            // 6. Clean shutdown sequence matching Equalizer APO's VSTPluginFilter::cleanup()
            fx->dispatcher(fx, static_cast<int32_t>(EffOpcode::StopProcess), 0, 0, nullptr, 0.0f);
            fx->dispatcher(fx, static_cast<int32_t>(EffOpcode::MainsChanged), 0, 0, nullptr, 0.0f);
            fx->dispatcher(fx, static_cast<int32_t>(EffOpcode::Close), 0, 0, nullptr, 0.0f);
        }

        (void)std::filesystem::remove_all(temp_root, ec);
    } catch (...) {
        CHECK(false);
    }

    return vst2comp::test::failures == 0 ? 0 : 1;
}
