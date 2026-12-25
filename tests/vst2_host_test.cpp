#include "check.hpp"
#include "vst2comp/config.hpp"
#include "vst2comp/fast_math.hpp"
#include "vst2comp/params.hpp"
#include "vst2comp/vst2_abi.hpp"

#include <windows.h>
#include <wil/resource.h>

#include <array>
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

intptr_t test_host_callback(AEffect* /*effect*/, int32_t opcode, int32_t /*index*/,
                            intptr_t /*value*/, void* /*ptr*/, float /*opt*/) noexcept {
    if (opcode == static_cast<int32_t>(HostOpcode::Version)) {
        return kVstVersion2400;
    }
    if (opcode == static_cast<int32_t>(HostOpcode::WillReplaceOrAccumulate)) {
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
            CHECK((flags_u & static_cast<uint32_t>(kEffFlagsHasEditor)) == 0u);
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

            // 2. Verify Equalizer APO's effEditGetRect never leaves rect uninitialized (Ticket #138 safety)
            VstRect* rect = nullptr;
            const intptr_t rect_res = fx->dispatcher(fx, static_cast<int32_t>(EffOpcode::EditGetRect),
                                                     0, 0, static_cast<void*>(&rect), 0.0f);
            CHECK(rect_res == 1);
            CHECK(rect != nullptr);
            CHECK(rect->right - rect->left == 0);
            CHECK(rect->bottom - rect->top == 0);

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
