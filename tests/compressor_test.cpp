#include "check.hpp"
#include "vst2comp/compressor.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>

namespace {

using namespace vst2comp;
using namespace vst2comp::dsp;

constexpr float kSampleRate = 48000.0f;
constexpr int32_t kBlockSize = 480; // 10 ms at 48 kHz (typical WASAPI / Equalizer APO block)

float measure_rms_db(const std::array<float, kBlockSize>& buf) noexcept {
    double sum = 0.0;
    for (const float s : buf) {
        sum += static_cast<double>(s) * static_cast<double>(s);
    }
    const auto mean = static_cast<float>(sum / static_cast<double>(buf.size()));
    return power_to_db(mean);
}

void fill_sine(std::array<float, kBlockSize>& buf, float amp, float freq_hz, int64_t start_sample) noexcept {
    const float w = 2.0f * std::numbers::pi_v<float> * freq_hz / kSampleRate;
    for (int32_t i = 0; i < kBlockSize; ++i) {
        buf[static_cast<size_t>(i)] = amp * std::sin(w * static_cast<float>(start_sample + i));
    }
}

} // namespace

int main() {
    // 1. Ratio 1:1 with auto_makeup=false and low signal is bit-exact passthrough
    {
        StereoCompressor comp;
        comp.prepare(kSampleRate);
        CompressorParams p = kPresets[static_cast<size_t>(PresetId::Balanced)].params;
        p.ratio = 1.0f;
        p.auto_makeup = false;
        p.makeup_gain_db = 0.0f;
        p.output_ceiling_db = 0.0f;
        comp.apply_params(p);
        comp.snap_smoothing();

        std::array<float, kBlockSize> in_l{};
        std::array<float, kBlockSize> in_r{};
        std::array<float, kBlockSize> out_l{};
        std::array<float, kBlockSize> out_r{};
        fill_sine(in_l, 0.25f, 1000.0f, 0);
        fill_sine(in_r, 0.15f, 700.0f, 0);

        comp.process_block(in_l.data(), in_r.data(), out_l.data(), out_r.data(), kBlockSize);

        float max_diff = 0.0f;
        for (size_t i = 0; i < kBlockSize; ++i) {
            max_diff = std::max(max_diff, std::fabs(out_l[i] - in_l[i]));
            max_diff = std::max(max_diff, std::fabs(out_r[i] - in_r[i]));
        }
        CHECK(max_diff < 1e-5f);
    }

    // 2. Exact steady-state compression ratio (hard knee, peak detector, DC/constant signal)
    {
        StereoCompressor comp;
        comp.prepare(kSampleRate);
        CompressorParams p{};
        p.threshold_db = -20.0f;
        p.ratio = 4.0f;
        p.knee_db = 0.0f;
        p.attack_ms = 1.0f;
        p.release_ms = 50.0f;
        p.auto_makeup = false;
        p.makeup_gain_db = 0.0f;
        p.rms_window_ms = 0.0f;     // pure peak
        p.sidechain_hpf_hz = 0.0f;  // off
        p.output_ceiling_db = 0.0f;
        comp.apply_params(p);
        comp.snap_smoothing();

        // Input at -8 dBFS -> 12 dB above -20 dB threshold -> 4:1 reduces to -20 + 3 = -17 dBFS (9 dB GR)
        const float amp = db_to_linear(-8.0f);
        std::array<float, kBlockSize> buf_l{};
        std::array<float, kBlockSize> buf_r{};
        for (int block = 0; block < 20; ++block) {
            buf_l.fill(amp);
            buf_r.fill(amp);
            comp.process_block(buf_l.data(), buf_r.data(), buf_l.data(), buf_r.data(), kBlockSize);
        }

        const float out_db = linear_to_db(buf_l.back());
        CHECK(std::fabs(out_db - (-17.0f)) < 0.05f);
        CHECK(std::fabs(comp.current_gain_reduction_db() - (-9.0f)) < 0.05f);
    }

    // 3. Soft knee reduces gain smoothly right at threshold (where hard knee has 0 dB GR)
    {
        StereoCompressor comp;
        comp.prepare(kSampleRate);
        CompressorParams p{};
        p.threshold_db = -20.0f;
        p.ratio = 4.0f;
        p.knee_db = 12.0f; // half_knee = 6 dB
        p.attack_ms = 1.0f;
        p.release_ms = 50.0f;
        p.auto_makeup = false;
        p.rms_window_ms = 0.0f;
        p.sidechain_hpf_hz = 0.0f;
        comp.apply_params(p);
        comp.snap_smoothing();

        // At input == threshold (-20 dBFS), Giannoulis formula gives:
        // (1/4 - 1) * (0 + 6)^2 / (2 * 12) = -0.75 * 36 / 24 = -1.125 dB
        const float amp = db_to_linear(-20.0f);
        std::array<float, kBlockSize> buf_l{};
        std::array<float, kBlockSize> buf_r{};
        for (int block = 0; block < 15; ++block) {
            buf_l.fill(amp);
            buf_r.fill(amp);
            comp.process_block(buf_l.data(), buf_r.data(), buf_l.data(), buf_r.data(), kBlockSize);
        }
        CHECK(std::fabs(comp.current_gain_reduction_db() - (-1.125f)) < 0.05f);
    }

    // 4. Stereo linking: loud left channel compresses quiet right channel by exact same factor
    {
        StereoCompressor comp;
        comp.prepare(kSampleRate);
        CompressorParams p{};
        p.threshold_db = -20.0f;
        p.ratio = 4.0f;
        p.knee_db = 0.0f;
        p.attack_ms = 1.0f;
        p.auto_makeup = false;
        p.rms_window_ms = 0.0f;
        p.sidechain_hpf_hz = 0.0f;
        comp.apply_params(p);
        comp.snap_smoothing();

        const float amp_l = db_to_linear(-8.0f);
        const float amp_r = db_to_linear(-30.0f);
        std::array<float, kBlockSize> buf_l{};
        std::array<float, kBlockSize> buf_r{};
        for (int block = 0; block < 15; ++block) {
            buf_l.fill(amp_l);
            buf_r.fill(amp_r);
            comp.process_block(buf_l.data(), buf_r.data(), buf_l.data(), buf_r.data(), kBlockSize);
        }

        const float gain_l = buf_l.back() / amp_l;
        const float gain_r = buf_r.back() / amp_r;
        CHECK(std::fabs(gain_l - gain_r) < 1e-4f);
    }

    // 5. Voice Call preset dramatically narrows the gap between a quiet speaker (-35 dBFS) and a loud speaker (-6 dBFS)
    {
        StereoCompressor comp;
        comp.prepare(kSampleRate);
        comp.apply_params(kPresets[static_cast<size_t>(PresetId::VoiceCall)].params);
        comp.snap_smoothing();

        std::array<float, kBlockSize> in_l{};
        std::array<float, kBlockSize> in_r{};
        std::array<float, kBlockSize> out_l{};
        std::array<float, kBlockSize> out_r{};

        // Quiet speaker: -35 dBFS RMS sine (amplitude = sqrt(2) * 10^(-35/20))
        const float quiet_amp = std::numbers::sqrt2_v<float> * db_to_linear(-35.0f);
        for (int block = 0; block < 40; ++block) {
            fill_sine(in_l, quiet_amp, 440.0f, static_cast<int64_t>(block) * kBlockSize);
            in_r = in_l;
            comp.process_block(in_l.data(), in_r.data(), out_l.data(), out_r.data(), kBlockSize);
        }
        const float quiet_out_db = measure_rms_db(out_l);

        // Loud speaker: -6 dBFS RMS sine
        const float loud_amp = std::numbers::sqrt2_v<float> * db_to_linear(-6.0f);
        for (int block = 0; block < 40; ++block) {
            fill_sine(in_l, loud_amp, 440.0f, static_cast<int64_t>(block) * kBlockSize);
            in_r = in_l;
            comp.process_block(in_l.data(), in_r.data(), out_l.data(), out_r.data(), kBlockSize);
        }
        const float loud_out_db = measure_rms_db(out_l);

        // Input gap was 29 dB; output gap should be compressed down to < 12 dB and quiet speaker boosted!
        const float out_gap_db = loud_out_db - quiet_out_db;
        CHECK(quiet_out_db > -26.0f); // quiet voice clearly boosted by auto-makeup
        CHECK(out_gap_db < 12.0f);    // dynamic gap shrunk from 29 dB to < 12 dB
        CHECK(out_gap_db > 0.0f);     // loud still slightly louder than quiet (natural!)
    }

    // 6. Sidechain HPF prevents 25 Hz sub-bass rumble from causing heavy compression
    {
        StereoCompressor comp_hpf;
        StereoCompressor comp_flat;
        comp_hpf.prepare(kSampleRate);
        comp_flat.prepare(kSampleRate);

        CompressorParams p = kPresets[static_cast<size_t>(PresetId::Balanced)].params;
        p.auto_makeup = false;
        p.sidechain_hpf_hz = 150.0f;
        comp_hpf.apply_params(p);
        comp_hpf.snap_smoothing();

        p.sidechain_hpf_hz = 0.0f;
        comp_flat.apply_params(p);
        comp_flat.snap_smoothing();

        std::array<float, kBlockSize> in_l{};
        std::array<float, kBlockSize> out_l{};
        std::array<float, kBlockSize> out_r{};
        for (int block = 0; block < 30; ++block) {
            fill_sine(in_l, 0.5f, 25.0f, static_cast<int64_t>(block) * kBlockSize);
            comp_hpf.process_block(in_l.data(), in_l.data(), out_l.data(), out_r.data(), kBlockSize);
            comp_flat.process_block(in_l.data(), in_l.data(), out_l.data(), out_r.data(), kBlockSize);
        }
        // HPF sidechain should compress significantly less than flat sidechain on 25 Hz rumble
        CHECK(comp_hpf.current_gain_reduction_db() > comp_flat.current_gain_reduction_db() + 5.0f);
    }

    // 7. Output ceiling strictly prevents clipping even on massive +18 dB transient spikes
    {
        StereoCompressor comp;
        comp.prepare(kSampleRate);
        CompressorParams p = kPresets[static_cast<size_t>(PresetId::VoiceCall)].params;
        p.output_ceiling_db = -1.0f;
        p.makeup_gain_db = 12.0f;
        comp.apply_params(p);
        comp.snap_smoothing();

        const float ceil_lin = db_to_linear(-1.0f);
        std::array<float, kBlockSize> buf_l{};
        std::array<float, kBlockSize> buf_r{};
        fill_sine(buf_l, 4.0f, 1000.0f, 0);
        buf_r = buf_l;
        comp.process_block(buf_l.data(), buf_r.data(), buf_l.data(), buf_r.data(), kBlockSize);

        for (size_t i = 0; i < kBlockSize; ++i) {
            CHECK(std::isfinite(buf_l[i]));
            CHECK(std::fabs(buf_l[i]) <= ceil_lin);
            CHECK(std::fabs(buf_r[i]) <= ceil_lin);
        }
    }

    // 8. NaN / Inf inputs never poison state or produce non-finite outputs
    {
        StereoCompressor comp;
        comp.prepare(kSampleRate);
        std::array<float, kBlockSize> buf_l{};
        std::array<float, kBlockSize> buf_r{};
        fill_sine(buf_l, 0.3f, 500.0f, 0);
        buf_r = buf_l;
        buf_l[10] = std::numeric_limits<float>::quiet_NaN();
        buf_r[20] = std::numeric_limits<float>::infinity();
        buf_l[30] = -std::numeric_limits<float>::infinity();

        comp.process_block(buf_l.data(), buf_r.data(), buf_l.data(), buf_r.data(), kBlockSize);
        for (size_t i = 0; i < kBlockSize; ++i) {
            CHECK(std::isfinite(buf_l[i]));
            CHECK(std::isfinite(buf_r[i]));
        }
        CHECK(std::isfinite(comp.current_gain_reduction_db()));
    }

    // 9. AtomicParamBank lock-free round-trip & display formatting
    {
        AtomicParamBank bank;
        const CompressorParams& vc = kPresets[static_cast<size_t>(PresetId::VoiceCall)].params;
        const uint32_t rev0 = bank.revision();
        bank.store_all(vc);
        CHECK(bank.revision() == rev0 + 1u);

        CompressorParams loaded{};
        bank.load_all(loaded);
        CHECK(loaded.enabled == vc.enabled);
        CHECK(std::fabs(loaded.threshold_db - vc.threshold_db) < 1e-3f);
        CHECK(std::fabs(loaded.ratio - vc.ratio) < 1e-3f);
        CHECK(std::fabs(loaded.attack_ms - vc.attack_ms) < 1e-2f);
        CHECK(std::fabs(loaded.release_ms - vc.release_ms) < 1e-1f);
        CHECK(loaded.auto_makeup == vc.auto_makeup);

        const auto disp = format_param_display(ParamId::ThresholdDb, bank.load_normalized(ParamId::ThresholdDb));
        CHECK(disp.view() == "-28.0");
    }

    // 10. Quick throughput check: 10 seconds of 48 kHz stereo audio (1000 blocks)
    {
        StereoCompressor comp;
        comp.prepare(kSampleRate);
        std::array<float, kBlockSize> buf_l{};
        std::array<float, kBlockSize> buf_r{};
        fill_sine(buf_l, 0.4f, 440.0f, 0);
        fill_sine(buf_r, 0.35f, 660.0f, 0);

        const auto t0 = std::chrono::steady_clock::now();
        for (int block = 0; block < 1000; ++block) {
            comp.process_block(buf_l.data(), buf_r.data(), buf_l.data(), buf_r.data(), kBlockSize);
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double us = static_cast<double>(
            std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
        const double realtime_x = 10'000'000.0 / std::max(us, 1.0);
        (void)std::printf("DSP benchmark: 10s of 48kHz stereo processed in %.1f us (%.0fx realtime)\n",
                          us, realtime_x);
        CHECK(realtime_x > 100.0);
    }

    return vst2comp::test::failures == 0 ? 0 : 1;
}
