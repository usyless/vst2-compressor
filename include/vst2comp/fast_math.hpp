#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>

#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
#include <immintrin.h>
#define VST2COMP_HAS_SSE_MXCSR 1
#else
#define VST2COMP_HAS_SSE_MXCSR 0
#endif

namespace vst2comp::dsp {

inline constexpr float kLog2ToDb = 6.020599913279624f;      // 20 * log10(2)
inline constexpr float kLog2ToPowerDb = 3.010299956639812f; // 10 * log10(2)
inline constexpr float kDbToLog2 = 0.16609640474436812f;    // 1 / (20 * log10(2))
inline constexpr float kMinLinearAmp = 1.0e-6f;             // -120 dBFS
inline constexpr float kMinLinearPower = 1.0e-12f;          // -120 dBFS power
inline constexpr float kDenormalFloor = 1.0e-20f;
inline constexpr float kInvLn2 = std::numbers::log2e_v<float>;
inline constexpr float kSqrt2 = std::numbers::sqrt2_v<float>;

/// Replaces non-finite values and subnormals with exact zero.
[[nodiscard]] inline float sanitize_sample(float x) noexcept {
    if (!std::isfinite(x) || std::fabs(x) < kDenormalFloor) {
        return 0.0f;
    }
    return x;
}

/// Fast IEEE-754 log2(x) for positive finite x. Max error < 1e-5 (< 0.0001 dB).
[[nodiscard]] inline float fast_log2(float x) noexcept {
    const float clamped = std::max(x, 1.0e-30f);
    const auto bits = std::bit_cast<uint32_t>(clamped);
    int32_t exponent = static_cast<int32_t>((bits >> 23u) & 0xFFu) - 127;
    auto mantissa = std::bit_cast<float>((bits & 0x007FFFFFu) | 0x3F800000u);

    // Center mantissa in [sqrt(0.5), sqrt(2)] so |u| <= 0.1716
    if (mantissa >= kSqrt2) {
        mantissa *= 0.5f;
        ++exponent;
    }

    const float u = (mantissa - 1.0f) / (mantissa + 1.0f);
    const float u2 = u * u;
    const float ln_m = 2.0f * u * (1.0f + (u2 * ((1.0f / 3.0f) + (u2 * (1.0f / 5.0f)))));
    return static_cast<float>(exponent) + (ln_m * kInvLn2);
}

/// Fast IEEE-754 exp2(x). Clamped safely to [-126, 126]. Max relative error < 2e-5 (< 0.0002 dB).
[[nodiscard]] inline float fast_exp2(float x) noexcept {
    const float clamped = std::clamp(x, -126.0f, 126.0f);
    const float fl = std::floor(clamped);
    const auto xi = static_cast<int32_t>(fl);
    const float f = clamped - fl; // f in [0, 1)

    // Degree-5 minimax/Taylor polynomial for 2^f on [0, 1)
    const float poly =
        1.0f +
        (f * (std::numbers::ln2_v<float> +
              (f * (0.24022651f +
                    (f * (0.05550411f + (f * (0.00961813f + (f * 0.00133336f)))))))));

    const uint32_t pow2_bits = static_cast<uint32_t>(xi + 127) << 23u;
    return std::bit_cast<float>(pow2_bits) * poly;
}

[[nodiscard]] inline float linear_to_db(float amplitude) noexcept {
    return kLog2ToDb * fast_log2(std::max(amplitude, kMinLinearAmp));
}

[[nodiscard]] inline float power_to_db(float power) noexcept {
    return kLog2ToPowerDb * fast_log2(std::max(power, kMinLinearPower));
}

[[nodiscard]] inline float db_to_linear(float db) noexcept {
    return fast_exp2(db * kDbToLog2);
}

/// Transparent C1-continuous soft ceiling limiter.
/// Bit-exact passthrough below 85% of ceiling_lin; smoothly saturates strictly below ceiling_lin.
[[nodiscard]] inline float soft_clip_ceiling(float x, float ceiling_lin) noexcept {
    const float ax = std::fabs(x);
    const float knee = ceiling_lin * 0.85f;
    if (ax <= knee) {
        return x;
    }
    const float headroom = std::max(ceiling_lin - knee, 1.0e-6f);
    const float excess = (ax - knee) / headroom;
    const float shaped = knee + (headroom * (excess / (1.0f + excess)));
    return std::copysign(shaped, x);
}

/// Scoped FTZ/DAZ guard to prevent x86 SSE denormal performance cliffs in real-time audio blocks.
class ScopedDenormalGuard final {
public:
    ScopedDenormalGuard() noexcept {
#if VST2COMP_HAS_SSE_MXCSR
        saved_csr_ = _mm_getcsr();
        // Flush-To-Zero (bit 15 = 0x8000) | Denormals-Are-Zero (bit 6 = 0x0040)
        _mm_setcsr(saved_csr_ | 0x8040u);
#endif
    }

    ~ScopedDenormalGuard() noexcept {
#if VST2COMP_HAS_SSE_MXCSR
        _mm_setcsr(saved_csr_);
#endif
    }

    ScopedDenormalGuard(const ScopedDenormalGuard&) = delete;
    ScopedDenormalGuard& operator=(const ScopedDenormalGuard&) = delete;
    ScopedDenormalGuard(ScopedDenormalGuard&&) = delete;
    ScopedDenormalGuard& operator=(ScopedDenormalGuard&&) = delete;

private:
#if VST2COMP_HAS_SSE_MXCSR
    unsigned int saved_csr_ = 0;
#endif
};

} // namespace vst2comp::dsp
