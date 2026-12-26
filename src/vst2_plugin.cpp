#include "vst2comp/compressor.hpp"
#include "vst2comp/config.hpp"
#include "vst2comp/config_watcher.hpp"
#include "vst2comp/editor.hpp"
#include "vst2comp/vst2_abi.hpp"
#include "vst2comp_version.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>

namespace {

using namespace vst2comp;
using namespace vst2comp::vst2;

constexpr size_t kMaxPluginInstances = 16;
constexpr int32_t kPluginUniqueId = fourcc('U', 'C', 'M', 'P');
constexpr std::string_view kEffectName = "usy Compressor";
constexpr std::string_view kVendorName = "usy";
constexpr std::string_view kProductName = "vst2-compressor";

std::atomic<HMODULE>& dll_module_handle() noexcept {
    static std::atomic<HMODULE> handle{nullptr};
    return handle;
}

void copy_cstr(char* dst, size_t max_chars, std::string_view src) noexcept {
    if (dst == nullptr || max_chars == 0) {
        return;
    }
    const size_t n = std::min(src.size(), max_chars - 1);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

class CompressorPlugin final {
public:
    CompressorPlugin() noexcept = default;

    ~CompressorPlugin() noexcept {
        editor_.close();
        watcher_.stop();
    }

    CompressorPlugin(const CompressorPlugin&) = delete;
    CompressorPlugin& operator=(const CompressorPlugin&) = delete;
    CompressorPlugin(CompressorPlugin&&) = delete;
    CompressorPlugin& operator=(CompressorPlugin&&) = delete;

    void init(AudioMasterCallback host_cb) noexcept {
        host_callback_ = host_cb;
        effect_ = AEffect{};
        effect_.magic = kEffectMagic;
        effect_.dispatcher = &vst_dispatcher;
        effect_.process = &vst_process;
        effect_.setParameter = &vst_set_parameter;
        effect_.getParameter = &vst_get_parameter;
        effect_.numPrograms = static_cast<int32_t>(kPresetCount);
        effect_.numParams = static_cast<int32_t>(kParamCount);
        effect_.numInputs = 2;
        effect_.numOutputs = 2;
        effect_.flags = static_cast<int32_t>(
            static_cast<uint32_t>(kEffFlagsCanReplacing) | static_cast<uint32_t>(kEffFlagsHasEditor));
        effect_.initialDelay = 0;
        effect_.ioRatio = 1.0f;
        effect_.object = this;
        effect_.user = nullptr;
        effect_.uniqueID = kPluginUniqueId;
        effect_.version = VST2COMP_VERSION_INT;
        effect_.processReplacing = &vst_process_replacing;
        effect_.processDoubleReplacing = nullptr;

        current_program_.store(static_cast<int32_t>(PresetId::Balanced), std::memory_order_relaxed);
        pending_sample_rate_.store(dsp::StereoCompressor::kDefaultSampleRate, std::memory_order_relaxed);
        applied_sample_rate_ = dsp::StereoCompressor::kDefaultSampleRate;
        hot_reload_enabled_ = true;
        initial_stamp_ = {};
        candidates_ = {};

        const CompressorParams& default_params = kPresets[static_cast<size_t>(PresetId::Balanced)].params;
        param_bank_.store_all(default_params);
        audio_params_ = default_params;
        synced_revision_ = param_bank_.revision();

        compressor_.prepare(dsp::StereoCompressor::kDefaultSampleRate);
        compressor_.apply_params(audio_params_);
        compressor_.snap_smoothing();

        editor_.bind(dll_module_handle().load(std::memory_order_acquire),
                     &effect_, host_callback_, &param_bank_, &current_program_);
    }

    [[nodiscard]] AEffect* effect_ptr() noexcept {
        return &effect_;
    }

    void on_open() noexcept {
        candidates_ = resolve_sidecar_candidates_from_module(dll_module_handle().load(std::memory_order_acquire));
        LoadedSidecarConfig cfg{};
        FileStamp stamp{};
        if (load_sidecar_config_from_candidates(candidates_, startup_buffer_, startup_ctx_, cfg, &stamp)) {
            initial_stamp_ = stamp;
            hot_reload_enabled_ = cfg.hot_reload;
            current_program_.store(static_cast<int32_t>(cfg.preset), std::memory_order_relaxed);
            param_bank_.store_all(cfg.params);
            audio_params_ = cfg.params;
            synced_revision_ = param_bank_.revision();
            compressor_.apply_params(audio_params_);
            compressor_.snap_smoothing();
        }
    }

    void on_close() noexcept {
        editor_.close();
        watcher_.stop();
        compressor_.reset();
    }

    [[nodiscard]] VstRect* editor_rect() noexcept {
        return editor_.rect();
    }

    [[nodiscard]] bool on_edit_open(HWND parent_hwnd) noexcept {
        return editor_.open(parent_hwnd);
    }

    void on_edit_close() noexcept {
        editor_.close();
    }

    void on_edit_idle() noexcept {
        editor_.idle();
    }

    void on_set_program(int32_t program) noexcept {
        if (program < 0 || std::cmp_greater_equal(program, kPresetCount)) {
            return;
        }
        current_program_.store(program, std::memory_order_relaxed);
        param_bank_.store_all(kPresets[static_cast<size_t>(program)].params);
    }

    [[nodiscard]] int32_t on_get_program() const noexcept {
        return current_program_.load(std::memory_order_relaxed);
    }

    void on_set_sample_rate(float sample_rate) noexcept {
        if (sample_rate > 0.0f) {
            pending_sample_rate_.store(sample_rate, std::memory_order_release);
        }
    }

    void on_mains_changed(bool active) noexcept {
        if (active) {
            sync_sample_rate_and_params(true);
        } else {
            watcher_.stop();
            compressor_.reset();
        }
    }

    void on_start_process() noexcept {
        sync_sample_rate_and_params(false);
        if (hot_reload_enabled_) {
            watcher_.start(candidates_, &param_bank_, &current_program_, initial_stamp_);
        }
    }

    void on_stop_process() noexcept {
        watcher_.stop();
    }

    void set_parameter(int32_t index, float value) noexcept {
        if (index < 0 || std::cmp_greater_equal(index, kParamCount)) {
            return;
        }
        param_bank_.store_normalized(static_cast<ParamId>(index), value);
    }

    [[nodiscard]] float get_parameter(int32_t index) const noexcept {
        if (index < 0 || std::cmp_greater_equal(index, kParamCount)) {
            return 0.0f;
        }
        return param_bank_.load_normalized(static_cast<ParamId>(index));
    }

    /// Real-time audio thread entry point: 100% wait-free, lock-free, zero heap allocations.
    void process_audio(float** inputs, float** outputs, int32_t num_frames, bool accumulate) noexcept {
        if (num_frames <= 0 || inputs == nullptr || outputs == nullptr) {
            return;
        }

        // 1. Check sample rate update (1 relaxed/acquire atomic load)
        const float sr = pending_sample_rate_.load(std::memory_order_acquire);
        if (sr != applied_sample_rate_) {
            compressor_.prepare(sr);
            applied_sample_rate_ = sr;
            param_bank_.load_all(audio_params_);
            compressor_.apply_params(audio_params_);
            compressor_.snap_smoothing();
            synced_revision_ = param_bank_.revision();
        } else {
            // 2. Check parameter revision (1 acquire atomic load in steady state)
            const uint32_t rev = param_bank_.revision();
            if (rev != synced_revision_) {
                param_bank_.load_all(audio_params_);
                compressor_.apply_params(audio_params_);
                synced_revision_ = rev;
            }
        }

        const float* in_l = inputs[0];
        const float* in_r = inputs[1];
        float* out_l = outputs[0];
        float* out_r = outputs[1];
        compressor_.process_block(in_l, in_r, out_l, out_r, num_frames, accumulate);
    }

private:
    void sync_sample_rate_and_params(bool snap) noexcept {
        const float sr = pending_sample_rate_.load(std::memory_order_acquire);
        if (sr != applied_sample_rate_) {
            compressor_.prepare(sr);
            applied_sample_rate_ = sr;
        } else if (snap) {
            compressor_.reset();
        }
        param_bank_.load_all(audio_params_);
        compressor_.apply_params(audio_params_);
        if (snap) {
            compressor_.snap_smoothing();
        }
        synced_revision_ = param_bank_.revision();
    }

    static CompressorPlugin* from_effect(AEffect* effect) noexcept {
        return effect != nullptr ? static_cast<CompressorPlugin*>(effect->object) : nullptr;
    }

    static intptr_t vst_dispatcher(AEffect* effect, int32_t opcode, int32_t index,
                                   intptr_t value, void* ptr, float opt) noexcept;
    static void vst_process(AEffect* effect, float** inputs, float** outputs, int32_t sample_frames) noexcept;
    static void vst_process_replacing(AEffect* effect, float** inputs, float** outputs, int32_t sample_frames) noexcept;
    static void vst_set_parameter(AEffect* effect, int32_t index, float value) noexcept;
    static float vst_get_parameter(AEffect* effect, int32_t index) noexcept;

    AEffect effect_{};
    AudioMasterCallback host_callback_ = nullptr;

    AtomicParamBank param_bank_{};
    std::atomic<int32_t> current_program_{0};
    std::atomic<float> pending_sample_rate_{dsp::StereoCompressor::kDefaultSampleRate};

    // Audio-thread-owned state
    dsp::StereoCompressor compressor_{};
    CompressorParams audio_params_{};
    float applied_sample_rate_ = dsp::StereoCompressor::kDefaultSampleRate;
    uint32_t synced_revision_ = 0;

    // Lifecycle / config state
    SidecarPathCandidates candidates_{};
    FileStamp initial_stamp_{};
    bool hot_reload_enabled_ = true;
    ConfigReadBuffer startup_buffer_{};
    glz::context startup_ctx_{};
    SidecarConfigWatcher watcher_{};
    Win32Editor editor_{};
};

struct PluginSlot {
    std::atomic<bool> in_use{false};
    CompressorPlugin plugin{};
};

struct PluginPool {
    std::array<PluginSlot, kMaxPluginInstances> slots{};

    [[nodiscard]] CompressorPlugin* acquire(AudioMasterCallback host_cb) noexcept {
        for (auto& slot : slots) {
            bool expected = false;
            if (slot.in_use.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
                slot.plugin.init(host_cb);
                return &slot.plugin;
            }
        }
        return nullptr;
    }

    void release(CompressorPlugin* plugin) noexcept {
        if (plugin == nullptr) {
            return;
        }
        for (auto& slot : slots) {
            if (&slot.plugin == plugin) {
                slot.plugin.on_close();
                slot.in_use.store(false, std::memory_order_release);
                return;
            }
        }
    }
};

PluginPool& plugin_pool() noexcept {
    static PluginPool pool{};
    return pool;
}

intptr_t CompressorPlugin::vst_dispatcher(AEffect* effect, int32_t opcode, int32_t index,
                                          intptr_t value, void* ptr, float opt) noexcept {
    CompressorPlugin* self = from_effect(effect);
    if (self == nullptr || opcode < 0 || opcode > 255) {
        return 0;
    }

    switch (static_cast<EffOpcode>(opcode)) {
        case EffOpcode::Open:
            self->on_open();
            return 0;

        case EffOpcode::Close:
            plugin_pool().release(self);
            return 0;

        case EffOpcode::SetProgram:
            self->on_set_program(static_cast<int32_t>(value));
            return 0;

        case EffOpcode::GetProgram:
            return self->on_get_program();

        case EffOpcode::GetProgramName: {
            const auto prog = static_cast<size_t>(std::clamp(self->on_get_program(), 0,
                                                             static_cast<int32_t>(kPresetCount - 1)));
            copy_cstr(static_cast<char*>(ptr), 24, kPresets[prog].display_name);
            return 1;
        }

        case EffOpcode::GetProgramNameIndexed: {
            if (index >= 0 && std::cmp_less(index, kPresetCount)) {
                copy_cstr(static_cast<char*>(ptr), 24, kPresets[static_cast<size_t>(index)].display_name);
                return 1;
            }
            return 0;
        }

        case EffOpcode::GetParamName: {
            if (index >= 0 && std::cmp_less(index, kParamCount)) {
                copy_cstr(static_cast<char*>(ptr), 32, kParamSpecs[static_cast<size_t>(index)].name);
            }
            return 0;
        }

        case EffOpcode::GetParamLabel: {
            if (index >= 0 && std::cmp_less(index, kParamCount)) {
                copy_cstr(static_cast<char*>(ptr), 16, kParamSpecs[static_cast<size_t>(index)].label);
            }
            return 0;
        }

        case EffOpcode::GetParamDisplay: {
            if (index >= 0 && std::cmp_less(index, kParamCount)) {
                const auto id = static_cast<ParamId>(index);
                const auto disp = format_param_display(id, self->get_parameter(index));
                copy_cstr(static_cast<char*>(ptr), 24, disp.view());
            }
            return 0;
        }

        case EffOpcode::SetSampleRate:
            self->on_set_sample_rate(opt);
            return 0;

        case EffOpcode::SetBlockSize:
            return 0;

        case EffOpcode::MainsChanged:
            self->on_mains_changed(value != 0);
            return 0;

        case EffOpcode::StartProcess:
            self->on_start_process();
            return 1;

        case EffOpcode::StopProcess:
            self->on_stop_process();
            return 1;

        case EffOpcode::EditGetRect:
            if (ptr != nullptr) {
                *static_cast<VstRect**>(ptr) = self->editor_rect();
            }
            return 1;

        case EffOpcode::EditOpen:
            return self->on_edit_open(static_cast<HWND>(ptr)) ? 1 : 0;

        case EffOpcode::EditClose:
            self->on_edit_close();
            return 0;

        case EffOpcode::EditIdle:
            self->on_edit_idle();
            return 0;

        case EffOpcode::EditTop:
            return 0;

        case EffOpcode::Identify:
            return fourcc('N', 'v', 'E', 'f');

        case EffOpcode::CanBeAutomated:
            return (index >= 0 && std::cmp_less(index, kParamCount)) ? 1 : 0;

        case EffOpcode::GetPlugCategory:
            return static_cast<intptr_t>(PlugCategory::Mastering);

        case EffOpcode::GetEffectName:
            copy_cstr(static_cast<char*>(ptr), 32, kEffectName);
            return 1;

        case EffOpcode::GetVendorString:
            copy_cstr(static_cast<char*>(ptr), 64, kVendorName);
            return 1;

        case EffOpcode::GetProductString:
            copy_cstr(static_cast<char*>(ptr), 64, kProductName);
            return 1;

        case EffOpcode::GetVendorVersion:
            return VST2COMP_VERSION_INT;

        case EffOpcode::GetVstVersion:
            return kVstVersion2400;

        default:
            return 0;
    }
}

void CompressorPlugin::vst_process(AEffect* effect, float** inputs, float** outputs,
                                   int32_t sample_frames) noexcept {
    if (CompressorPlugin* self = from_effect(effect); self != nullptr) {
        self->process_audio(inputs, outputs, sample_frames, true);
    }
}

void CompressorPlugin::vst_process_replacing(AEffect* effect, float** inputs, float** outputs,
                                             int32_t sample_frames) noexcept {
    if (CompressorPlugin* self = from_effect(effect); self != nullptr) {
        self->process_audio(inputs, outputs, sample_frames, false);
    }
}

void CompressorPlugin::vst_set_parameter(AEffect* effect, int32_t index, float value) noexcept {
    if (CompressorPlugin* self = from_effect(effect); self != nullptr) {
        self->set_parameter(index, value);
    }
}

float CompressorPlugin::vst_get_parameter(AEffect* effect, int32_t index) noexcept {
    const CompressorPlugin* self = from_effect(effect);
    return self != nullptr ? self->get_parameter(index) : 0.0f;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE hinst_dll, DWORD fdw_reason, LPVOID lpv_reserved) {
    if (fdw_reason == DLL_PROCESS_ATTACH) {
        dll_module_handle().store(hinst_dll, std::memory_order_release);
        (void)DisableThreadLibraryCalls(hinst_dll);
    } else if (fdw_reason == DLL_PROCESS_DETACH && lpv_reserved == nullptr) {
        vst2comp::Win32Editor::unregister_window_class(
            dll_module_handle().load(std::memory_order_acquire));
    }
    return TRUE;
}

extern "C" vst2comp::vst2::AEffect* VSTPluginMain(vst2comp::vst2::AudioMasterCallback audio_master) {
    if (audio_master != nullptr &&
        audio_master(nullptr, static_cast<int32_t>(HostOpcode::Version), 0, 0, nullptr, 0.0f) == 0) {
        return nullptr;
    }

    CompressorPlugin* instance = plugin_pool().acquire(audio_master);
    return instance != nullptr ? instance->effect_ptr() : nullptr;
}
