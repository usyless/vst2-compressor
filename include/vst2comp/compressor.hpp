#pragma once

#include "vst2comp/fast_math.hpp"
#include "vst2comp/params.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace vst2comp::dsp {

/// Real-time, zero-allocation, lock-free stereo-linked dynamic range compressor.
///
/// Signal flow (zero latency):
///   Input (L, R) -> NaN/subnormal sanitize
///     -> Sidechain 1-pole HPF (optional) -> RMS or Peak stereo-linked detector
///     -> Quadratic soft-knee gain computer (dB) -> Branching attack/release smoother (dB)
///     -> Auto/manual makeup gain -> Transparent soft output ceiling -> Dry/wet blend -> Output (L, R)
class alignas(64) StereoCompressor final {
public:
    static constexpr float kDefaultSampleRate = 48000.0f;
    static constexpr float kMinSampleRate = 8000.0f;
    static constexpr float kMaxSampleRate = 384000.0f;
    static constexpr float kParamSmoothMs = 15.0f;
    static constexpr float kMaxAutoMakeupDb = 24.0f;

    StereoCompressor() noexcept {
        prepare(kDefaultSampleRate);
        apply_params(kPresets[static_cast<size_t>(PresetId::Balanced)].params);
        snap_smoothing();
    }

    void prepare(float sample_rate) noexcept {
        sample_rate_ = std::isfinite(sample_rate)
                           ? std::clamp(sample_rate, kMinSampleRate, kMaxSampleRate)
                           : kDefaultSampleRate;
        param_smooth_coeff_ = 1.0f - time_ms_to_coeff(kParamSmoothMs, sample_rate_);
        recompute_coefficients();
        reset();
    }

    void reset() noexcept {
        sc_hpf_prev_in_l_ = 0.0f;
        sc_hpf_prev_out_l_ = 0.0f;
        sc_hpf_prev_in_r_ = 0.0f;
        sc_hpf_prev_out_r_ = 0.0f;
        rms_power_ = 0.0f;
        env_gr_db_ = 0.0f;
        snap_smoothing();
    }

    void apply_params(const CompressorParams& params) noexcept {
        params_ = params;
        params_.clamp();
        recompute_coefficients();
    }

    /// Instantly snaps smoothed target gains/mix (for tests or initial startup before audio runs).
    void snap_smoothing() noexcept {
        smooth_makeup_db_ = target_makeup_db_;
        smooth_wet_mix_ = target_wet_mix_;
        smooth_ceiling_lin_ = target_ceiling_lin_;
    }

    [[nodiscard]] float current_gain_reduction_db() const noexcept {
        return env_gr_db_;
    }

    [[nodiscard]] float effective_makeup_db() const noexcept {
        return target_makeup_db_;
    }

    [[nodiscard]] float sample_rate() const noexcept {
        return sample_rate_;
    }

    /// Processes a block of stereo (or mono if in_r/out_r is null) audio frames.
    /// Safe for in-place processing (in_l == out_l, in_r == out_r). Zero allocations, zero locks.
    void process_block(const float* in_l, const float* in_r, float* out_l, float* out_r,
                       int32_t num_frames, bool accumulate = false) noexcept {
        if (num_frames <= 0 || in_l == nullptr || out_l == nullptr) {
            return;
        }

        const ScopedDenormalGuard denormal_guard{};

        const bool has_right = (in_r != nullptr && out_r != nullptr);
        const bool use_hpf = sc_hpf_enabled_;
        const bool use_rms = rms_enabled_;
        const float hpf_a = sc_hpf_a_;
        const float rms_c = rms_coeff_;
        const float thresh = params_.threshold_db;
        const float knee = params_.knee_db;
        const float half_knee = 0.5f * knee;
        const float inv_2knee = (knee > 1.0e-4f) ? (1.0f / (2.0f * knee)) : 0.0f;
        const float slope = (1.0f / params_.ratio) - 1.0f; // <= 0
        const float alpha_a = alpha_attack_;
        const float alpha_r = alpha_release_;
        const float smooth_c = param_smooth_coeff_;
        const float target_makeup = target_makeup_db_;
        const float target_wet = target_wet_mix_;
        const float target_ceil = target_ceiling_lin_;

        // Load hot state into local registers for the duration of the block
        float hpf_in_l = sc_hpf_prev_in_l_;
        float hpf_out_l = sc_hpf_prev_out_l_;
        float hpf_in_r = sc_hpf_prev_in_r_;
        float hpf_out_r = sc_hpf_prev_out_r_;
        float rms_pow = rms_power_;
        float env_gr = env_gr_db_;
        float s_makeup = smooth_makeup_db_;
        float s_wet = smooth_wet_mix_;
        float s_ceil = smooth_ceiling_lin_;

        for (int32_t i = 0; i < num_frames; ++i) {
            const float dry_l = sanitize_sample(in_l[i]);
            const float dry_r = has_right ? sanitize_sample(in_r[i]) : dry_l;

            // 1. Optional sidechain 1-pole HPF (detector path only)
            float sc_l = dry_l;
            float sc_r = dry_r;
            if (use_hpf) {
                const float y_l = hpf_a * (hpf_out_l + dry_l - hpf_in_l);
                hpf_in_l = dry_l;
                hpf_out_l = y_l;
                sc_l = y_l;

                if (has_right) {
                    const float y_r = hpf_a * (hpf_out_r + dry_r - hpf_in_r);
                    hpf_in_r = dry_r;
                    hpf_out_r = y_r;
                    sc_r = y_r;
                } else {
                    sc_r = y_l;
                }
            }

            // 2. Stereo-linked detector level in dB
            float input_db = -120.0f;
            if (use_rms) {
                const float inst_power =
                    has_right ? (0.5f * ((sc_l * sc_l) + (sc_r * sc_r))) : (sc_l * sc_l);
                rms_pow += rms_c * (inst_power - rms_pow);
                input_db = power_to_db(rms_pow);
            } else {
                const float peak = has_right ? std::max(std::fabs(sc_l), std::fabs(sc_r)) : std::fabs(sc_l);
                input_db = linear_to_db(peak);
            }

            // 3. Soft-knee gain computer (Giannoulis et al., JAES 2012)
            const float over_db = input_db - thresh;
            float target_gr_db = 0.0f;
            if (over_db <= -half_knee) {
                target_gr_db = 0.0f;
            } else if (over_db < half_knee && inv_2knee > 0.0f) {
                const float delta = over_db + half_knee;
                target_gr_db = slope * (delta * delta) * inv_2knee;
            } else {
                target_gr_db = slope * over_db;
            }

            // 4. Branching log-domain attack/release ballistics (zero overshoot)
            const float coeff = (target_gr_db < env_gr) ? alpha_a : alpha_r;
            env_gr = (coeff * env_gr) + ((1.0f - coeff) * target_gr_db);

            // 5. Smooth parameter transitions (clickless bypass & live JSON reload)
            s_makeup += smooth_c * (target_makeup - s_makeup);
            s_wet += smooth_c * (target_wet - s_wet);
            s_ceil += smooth_c * (target_ceil - s_ceil);

            // 6. Apply gain, soft ceiling, and dry/wet mix
            const float gain_lin = db_to_linear(env_gr + s_makeup);
            const float wet_l = soft_clip_ceiling(dry_l * gain_lin, s_ceil);
            const float final_l = dry_l + (s_wet * (wet_l - dry_l));

            if (accumulate) {
                out_l[i] += final_l;
            } else {
                out_l[i] = final_l;
            }

            if (has_right) {
                const float wet_r = soft_clip_ceiling(dry_r * gain_lin, s_ceil);
                const float final_r = dry_r + (s_wet * (wet_r - dry_r));
                if (accumulate) {
                    out_r[i] += final_r;
                } else {
                    out_r[i] = final_r;
                }
            }
        }

        // Write back register state (flushing tiny residual state to zero)
        sc_hpf_prev_in_l_ = sanitize_sample(hpf_in_l);
        sc_hpf_prev_out_l_ = sanitize_sample(hpf_out_l);
        sc_hpf_prev_in_r_ = sanitize_sample(hpf_in_r);
        sc_hpf_prev_out_r_ = sanitize_sample(hpf_out_r);
        rms_power_ = (rms_pow > kDenormalFloor) ? rms_pow : 0.0f;
        env_gr_db_ = (std::fabs(env_gr) > 1.0e-7f) ? env_gr : 0.0f;
        smooth_makeup_db_ = s_makeup;
        smooth_wet_mix_ = s_wet;
        smooth_ceiling_lin_ = s_ceil;
    }

private:
    [[nodiscard]] static float time_ms_to_coeff(float time_ms, float sr) noexcept {
        if (time_ms <= 0.0f) {
            return 0.0f;
        }
        return std::exp(-1000.0f / (time_ms * sr));
    }

    void recompute_coefficients() noexcept {
        alpha_attack_ = time_ms_to_coeff(params_.attack_ms, sample_rate_);
        alpha_release_ = time_ms_to_coeff(params_.release_ms, sample_rate_);

        rms_enabled_ = (params_.rms_window_ms > 0.05f);
        rms_coeff_ = rms_enabled_ ? (1.0f - time_ms_to_coeff(params_.rms_window_ms, sample_rate_)) : 1.0f;

        sc_hpf_enabled_ = (params_.sidechain_hpf_hz > 1.0f);
        if (sc_hpf_enabled_) {
            const float fc = std::min(params_.sidechain_hpf_hz, 0.45f * sample_rate_);
            const float omega = 2.0f * std::numbers::pi_v<float> * fc / sample_rate_;
            sc_hpf_a_ = 1.0f / (1.0f + omega);
        } else {
            sc_hpf_a_ = 1.0f;
        }

        float auto_gain = 0.0f;
        if (params_.auto_makeup) {
            const float compression_factor = 1.0f - (1.0f / params_.ratio);
            auto_gain = std::clamp(0.5f * (-params_.threshold_db) * compression_factor, 0.0f, kMaxAutoMakeupDb);
        }
        target_makeup_db_ = auto_gain + params_.makeup_gain_db;
        target_wet_mix_ = params_.enabled ? params_.mix : 0.0f;
        target_ceiling_lin_ = db_to_linear(params_.output_ceiling_db);
    }

    CompressorParams params_{};
    float sample_rate_ = kDefaultSampleRate;

    // Precomputed DSP coefficients
    float alpha_attack_ = 0.0f;
    float alpha_release_ = 0.0f;
    float rms_coeff_ = 1.0f;
    float sc_hpf_a_ = 1.0f;
    float param_smooth_coeff_ = 0.0f;
    float target_makeup_db_ = 0.0f;
    float target_wet_mix_ = 1.0f;
    float target_ceiling_lin_ = 1.0f;
    bool rms_enabled_ = true;
    bool sc_hpf_enabled_ = true;

    // Filter & envelope states
    float sc_hpf_prev_in_l_ = 0.0f;
    float sc_hpf_prev_out_l_ = 0.0f;
    float sc_hpf_prev_in_r_ = 0.0f;
    float sc_hpf_prev_out_r_ = 0.0f;
    float rms_power_ = 0.0f;
    float env_gr_db_ = 0.0f;

    // Smoothed parameter states
    float smooth_makeup_db_ = 0.0f;
    float smooth_wet_mix_ = 1.0f;
    float smooth_ceiling_lin_ = 1.0f;
};

} // namespace vst2comp::dsp
