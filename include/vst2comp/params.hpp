#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include <usylibpp/strings.hpp>

namespace vst2comp {

enum class ParamId : uint8_t {
    Enabled = 0,
    ThresholdDb,
    Ratio,
    KneeDb,
    AttackMs,
    ReleaseMs,
    MakeupGainDb,
    AutoMakeup,
    RmsWindowMs,
    SidechainHpfHz,
    Mix,
    OutputCeilingDb,
    Count,
};

inline constexpr size_t kParamCount = static_cast<size_t>(ParamId::Count);

enum class PresetId : uint8_t {
    Balanced = 0,
    QuietListening,
    VoiceCall,
    GentleLeveler,
    Count,
};

inline constexpr size_t kPresetCount = static_cast<size_t>(PresetId::Count);

struct ParamSpec {
    std::string_view name;  // Short ASCII identifier (no spaces) for Equalizer APO config.txt
    std::string_view label; // Unit suffix (e.g. "dB", "ms")
    float min_val = 0.0f;
    float max_val = 1.0f;
    float default_val = 0.0f;
    bool is_bool = false;
    bool is_log = false;
};

inline constexpr std::array<ParamSpec, kParamCount> kParamSpecs{{
    {.name = "Enabled", .label = "", .min_val = 0.0f, .max_val = 1.0f, .default_val = 1.0f, .is_bool = true},
    {.name = "Threshold", .label = "dB", .min_val = -60.0f, .max_val = 0.0f, .default_val = -24.0f},
    {.name = "Ratio", .label = ":1", .min_val = 1.0f, .max_val = 20.0f, .default_val = 4.0f},
    {.name = "Knee", .label = "dB", .min_val = 0.0f, .max_val = 24.0f, .default_val = 6.0f},
    {.name = "Attack", .label = "ms", .min_val = 0.1f, .max_val = 200.0f, .default_val = 10.0f, .is_log = true},
    {.name = "Release", .label = "ms", .min_val = 10.0f, .max_val = 2000.0f, .default_val = 150.0f, .is_log = true},
    {.name = "Makeup", .label = "dB", .min_val = -24.0f, .max_val = 36.0f, .default_val = 0.0f},
    {.name = "AutoMakeup", .label = "", .min_val = 0.0f, .max_val = 1.0f, .default_val = 1.0f, .is_bool = true},
    {.name = "RmsMs", .label = "ms", .min_val = 0.0f, .max_val = 100.0f, .default_val = 10.0f},
    {.name = "ScHpfHz", .label = "Hz", .min_val = 0.0f, .max_val = 300.0f, .default_val = 80.0f},
    {.name = "Mix", .label = "%", .min_val = 0.0f, .max_val = 1.0f, .default_val = 1.0f},
    {.name = "Ceiling", .label = "dB", .min_val = -12.0f, .max_val = 0.0f, .default_val = -0.5f},
},};

struct CompressorParams {
    bool enabled = true;
    float threshold_db = -24.0f;
    float ratio = 4.0f;
    float knee_db = 6.0f;
    float attack_ms = 10.0f;
    float release_ms = 150.0f;
    float makeup_gain_db = 0.0f;
    bool auto_makeup = true;
    float rms_window_ms = 10.0f;
    float sidechain_hpf_hz = 80.0f;
    float mix = 1.0f;
    float output_ceiling_db = -0.5f;

    constexpr void clamp() noexcept {
        const auto clamp_f = [](float v, ParamId id) noexcept -> float {
            const auto& spec = kParamSpecs[static_cast<size_t>(id)];
            if (!std::isfinite(v)) {
                return spec.default_val;
            }
            return std::clamp(v, spec.min_val, spec.max_val);
        };
        threshold_db = clamp_f(threshold_db, ParamId::ThresholdDb);
        ratio = clamp_f(ratio, ParamId::Ratio);
        knee_db = clamp_f(knee_db, ParamId::KneeDb);
        attack_ms = clamp_f(attack_ms, ParamId::AttackMs);
        release_ms = clamp_f(release_ms, ParamId::ReleaseMs);
        makeup_gain_db = clamp_f(makeup_gain_db, ParamId::MakeupGainDb);
        rms_window_ms = clamp_f(rms_window_ms, ParamId::RmsWindowMs);
        sidechain_hpf_hz = clamp_f(sidechain_hpf_hz, ParamId::SidechainHpfHz);
        mix = clamp_f(mix, ParamId::Mix);
        output_ceiling_db = clamp_f(output_ceiling_db, ParamId::OutputCeilingDb);
    }

    [[nodiscard]] float get_plain(ParamId id) const noexcept {
        switch (id) {
            case ParamId::Enabled: return enabled ? 1.0f : 0.0f;
            case ParamId::ThresholdDb: return threshold_db;
            case ParamId::Ratio: return ratio;
            case ParamId::KneeDb: return knee_db;
            case ParamId::AttackMs: return attack_ms;
            case ParamId::ReleaseMs: return release_ms;
            case ParamId::MakeupGainDb: return makeup_gain_db;
            case ParamId::AutoMakeup: return auto_makeup ? 1.0f : 0.0f;
            case ParamId::RmsWindowMs: return rms_window_ms;
            case ParamId::SidechainHpfHz: return sidechain_hpf_hz;
            case ParamId::Mix: return mix;
            case ParamId::OutputCeilingDb: return output_ceiling_db;
            case ParamId::Count: break;
        }
        return 0.0f;
    }

    void set_plain(ParamId id, float value) noexcept {
        const auto& spec = kParamSpecs[static_cast<size_t>(id)];
        const float v = std::isfinite(value) ? std::clamp(value, spec.min_val, spec.max_val) : spec.default_val;
        switch (id) {
            case ParamId::Enabled: enabled = (v >= 0.5f); break;
            case ParamId::ThresholdDb: threshold_db = v; break;
            case ParamId::Ratio: ratio = v; break;
            case ParamId::KneeDb: knee_db = v; break;
            case ParamId::AttackMs: attack_ms = v; break;
            case ParamId::ReleaseMs: release_ms = v; break;
            case ParamId::MakeupGainDb: makeup_gain_db = v; break;
            case ParamId::AutoMakeup: auto_makeup = (v >= 0.5f); break;
            case ParamId::RmsWindowMs: rms_window_ms = v; break;
            case ParamId::SidechainHpfHz: sidechain_hpf_hz = v; break;
            case ParamId::Mix: mix = v; break;
            case ParamId::OutputCeilingDb: output_ceiling_db = v; break;
            case ParamId::Count: break;
        }
    }
};

struct PresetInfo {
    std::string_view key;
    std::string_view display_name;
    CompressorParams params;
};

inline constexpr std::array<PresetInfo, kPresetCount> kPresets{{
    {
        .key = "balanced",
        .display_name = "Balanced",
        .params = {
            .enabled = true,
            .threshold_db = -24.0f,
            .ratio = 4.0f,
            .knee_db = 6.0f,
            .attack_ms = 10.0f,
            .release_ms = 150.0f,
            .makeup_gain_db = 0.0f,
            .auto_makeup = true,
            .rms_window_ms = 10.0f,
            .sidechain_hpf_hz = 80.0f,
            .mix = 1.0f,
            .output_ceiling_db = -0.5f,
        },
    },
    {
        .key = "quiet_listening",
        .display_name = "Quiet Listening",
        .params = {
            .enabled = true,
            .threshold_db = -32.0f,
            .ratio = 5.0f,
            .knee_db = 10.0f,
            .attack_ms = 8.0f,
            .release_ms = 220.0f,
            .makeup_gain_db = 0.0f,
            .auto_makeup = true,
            .rms_window_ms = 15.0f,
            .sidechain_hpf_hz = 90.0f,
            .mix = 1.0f,
            .output_ceiling_db = -1.0f,
        },
    },
    {
        .key = "voice_call",
        .display_name = "Voice Call",
        .params = {
            .enabled = true,
            .threshold_db = -28.0f,
            .ratio = 6.0f,
            .knee_db = 8.0f,
            .attack_ms = 5.0f,
            .release_ms = 180.0f,
            .makeup_gain_db = 0.0f,
            .auto_makeup = true,
            .rms_window_ms = 12.0f,
            .sidechain_hpf_hz = 100.0f,
            .mix = 1.0f,
            .output_ceiling_db = -0.5f,
        },
    },
    {
        .key = "gentle_leveler",
        .display_name = "Gentle Leveler",
        .params = {
            .enabled = true,
            .threshold_db = -20.0f,
            .ratio = 2.5f,
            .knee_db = 8.0f,
            .attack_ms = 15.0f,
            .release_ms = 200.0f,
            .makeup_gain_db = 0.0f,
            .auto_makeup = true,
            .rms_window_ms = 20.0f,
            .sidechain_hpf_hz = 80.0f,
            .mix = 1.0f,
            .output_ceiling_db = -0.5f,
        },
    },
},};

[[nodiscard]] inline float plain_to_normalized(ParamId id, float plain) noexcept {
    const auto& spec = kParamSpecs[static_cast<size_t>(id)];
    const float clamped = std::isfinite(plain) ? std::clamp(plain, spec.min_val, spec.max_val) : spec.default_val;
    if (spec.is_bool) {
        return clamped >= 0.5f ? 1.0f : 0.0f;
    }
    if (spec.is_log) {
        const float ratio = spec.max_val / spec.min_val;
        return std::clamp(std::log(clamped / spec.min_val) / std::log(ratio), 0.0f, 1.0f);
    }
    return std::clamp((clamped - spec.min_val) / (spec.max_val - spec.min_val), 0.0f, 1.0f);
}

[[nodiscard]] inline float normalized_to_plain(ParamId id, float norm) noexcept {
    const auto& spec = kParamSpecs[static_cast<size_t>(id)];
    const float clamped = std::isfinite(norm) ? std::clamp(norm, 0.0f, 1.0f) : 0.0f;
    if (spec.is_bool) {
        return clamped >= 0.5f ? 1.0f : 0.0f;
    }
    if (spec.is_log) {
        const float ratio = spec.max_val / spec.min_val;
        return spec.min_val * std::pow(ratio, clamped);
    }
    return spec.min_val + (clamped * (spec.max_val - spec.min_val));
}

[[nodiscard]] inline float plain_to_ui_value(ParamId id, float plain) noexcept {
    return (id == ParamId::Mix) ? (plain * 100.0f) : plain;
}

[[nodiscard]] inline float ui_value_to_plain(ParamId id, float ui_value) noexcept {
    return (id == ParamId::Mix) ? (ui_value * 0.01f) : ui_value;
}

[[nodiscard]] inline bool parse_param_number(ParamId id, std::string_view text, float& out_plain) noexcept {
    const auto is_space = [](char c) noexcept -> bool {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    while (!text.empty() && is_space(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && is_space(text.back())) {
        text.remove_suffix(1);
    }
    if (text.empty()) {
        return false;
    }

    float parsed_ui = 0.0f;
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, parsed_ui);
    if (ec != std::errc{} || ptr == begin || !std::isfinite(parsed_ui)) {
        return false;
    }

    const auto& spec = kParamSpecs[static_cast<size_t>(id)];
    const float plain = ui_value_to_plain(id, parsed_ui);
    out_plain = std::clamp(plain, spec.min_val, spec.max_val);
    return true;
}

[[nodiscard]] inline usylibpp::strings::FixedString<32> format_param_display(ParamId id, float norm) noexcept {
    usylibpp::strings::FixedString<32> out;
    const auto& spec = kParamSpecs[static_cast<size_t>(id)];
    const float plain = normalized_to_plain(id, norm);
    if (spec.is_bool) {
        out.assign(plain >= 0.5f ? "On" : "Off");
        return out;
    }
    const float display_val = plain_to_ui_value(id, plain);
    std::array<char, 24> buf{};
    const auto [ptr, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), display_val,
                                         std::chars_format::fixed, 1);
    if (ec == std::errc{}) {
        out.assign(std::string_view{buf.data(), static_cast<size_t>(ptr - buf.data())});
    } else {
        out.assign("0.0");
    }
    return out;
}

/// Wait-free, lock-free, zero-allocation parameter bank shared between host/watcher threads and audio thread.
class alignas(64) AtomicParamBank final {
public:
    static_assert(std::atomic<float>::is_always_lock_free, "std::atomic<float> must be lock-free");
    static_assert(std::atomic<uint32_t>::is_always_lock_free, "std::atomic<uint32_t> must be lock-free");

    AtomicParamBank() noexcept {
        store_all(kPresets[static_cast<size_t>(PresetId::Balanced)].params);
    }

    void store_all(const CompressorParams& params) noexcept {
        for (size_t i = 0; i < kParamCount; ++i) {
            const auto id = static_cast<ParamId>(i);
            values_[i].store(plain_to_normalized(id, params.get_plain(id)), std::memory_order_relaxed);
        }
        revision_.fetch_add(1u, std::memory_order_release);
    }

    void store_normalized(ParamId id, float norm) noexcept {
        const auto idx = static_cast<size_t>(id);
        if (idx >= kParamCount) {
            return;
        }
        const float clamped = std::isfinite(norm) ? std::clamp(norm, 0.0f, 1.0f) : 0.0f;
        values_[idx].store(clamped, std::memory_order_relaxed);
        revision_.fetch_add(1u, std::memory_order_release);
    }

    [[nodiscard]] float load_normalized(ParamId id) const noexcept {
        const auto idx = static_cast<size_t>(id);
        if (idx >= kParamCount) {
            return 0.0f;
        }
        return values_[idx].load(std::memory_order_relaxed);
    }

    [[nodiscard]] uint32_t revision() const noexcept {
        return revision_.load(std::memory_order_acquire);
    }

    /// Wait-free snapshot read for the real-time audio thread.
    void load_all(CompressorParams& out) const noexcept {
        for (size_t i = 0; i < kParamCount; ++i) {
            const auto id = static_cast<ParamId>(i);
            const float norm = values_[i].load(std::memory_order_relaxed);
            out.set_plain(id, normalized_to_plain(id, norm));
        }
    }

private:
    std::array<std::atomic<float>, kParamCount> values_{};
    std::atomic<uint32_t> revision_{0u};
};

} // namespace vst2comp
