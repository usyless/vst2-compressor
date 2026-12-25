#include "check.hpp"
#include "vst2comp/config.hpp"

#include <cmath>
#include <string_view>

int main() {
    using namespace vst2comp;

    glz::context ctx{};

    // 1. Minimal preset-only JSON
    {
        LoadedSidecarConfig cfg{};
        const bool ok = parse_sidecar_json(R"({"preset": "voice_call"})", cfg, ctx);
        CHECK(ok);
        CHECK(cfg.preset == PresetId::VoiceCall);
        CHECK(cfg.hot_reload);
        CHECK(cfg.params.threshold_db == -28.0f);
        CHECK(cfg.params.ratio == 6.0f);
        CHECK(cfg.params.attack_ms == 5.0f);
        CHECK(cfg.params.sidechain_hpf_hz == 100.0f);
    }

    // 2. Preset + field overrides + unknown comment keys ignored
    {
        LoadedSidecarConfig cfg{};
        const bool ok = parse_sidecar_json(
            R"({
                "_comment": "late night movie config",
                "preset": "Quiet Listening",
                "threshold_db": -35.0,
                "makeup_gain_db": 2.5,
                "hot_reload": false
            })",
            cfg, ctx);
        CHECK(ok);
        CHECK(cfg.preset == PresetId::QuietListening);
        CHECK(!cfg.hot_reload);
        CHECK(std::fabs(cfg.params.threshold_db - (-35.0f)) < 1e-4f);
        CHECK(std::fabs(cfg.params.ratio - 5.0f) < 1e-4f);
        CHECK(std::fabs(cfg.params.makeup_gain_db - 2.5f) < 1e-4f);
    }

    // 3. Out-of-range values are safely clamped
    {
        LoadedSidecarConfig cfg{};
        const bool ok = parse_sidecar_json(
            R"({"threshold_db": -999.0, "ratio": 500.0, "mix": 3.0, "output_ceiling_db": 12.0})",
            cfg, ctx);
        CHECK(ok);
        CHECK(cfg.params.threshold_db == -60.0f);
        CHECK(cfg.params.ratio == 20.0f);
        CHECK(cfg.params.mix == 1.0f);
        CHECK(cfg.params.output_ceiling_db == 0.0f);
    }

    // 4. Malformed JSON fails without mutating existing config
    {
        LoadedSidecarConfig cfg{};
        cfg.params.threshold_db = -19.0f;
        const bool ok = parse_sidecar_json(R"({"threshold_db": -30.0, broken)", cfg, ctx);
        CHECK(!ok);
        CHECK(cfg.params.threshold_db == -19.0f);
    }

    // 5. Path resolution (primary in DLL dir + Equalizer APO config\ fallback)
    {
        const auto paths = resolve_sidecar_candidates(
            L"C:\\Program Files\\EqualizerAPO\\VSTPlugins\\vst2-compressor.dll");
        CHECK(paths.has_primary);
        CHECK(paths.has_fallback);
        CHECK(paths.primary_dir.view() == L"C:\\Program Files\\EqualizerAPO\\VSTPlugins");
        CHECK(paths.primary_file.view() == L"C:\\Program Files\\EqualizerAPO\\VSTPlugins\\vst2-compressor.json");
        CHECK(paths.fallback_dir.view() == L"C:\\Program Files\\EqualizerAPO\\config");
        CHECK(paths.fallback_file.view() == L"C:\\Program Files\\EqualizerAPO\\config\\vst2-compressor.json");
    }

    // 6. Renamed DLL resolves its own matching sidecar filename
    {
        const auto paths = resolve_sidecar_candidates(
            L"C:\\Program Files\\EqualizerAPO\\VSTPlugins\\vst2-compressor-voice.dll");
        CHECK(paths.primary_file.view() == L"C:\\Program Files\\EqualizerAPO\\VSTPlugins\\vst2-compressor-voice.json");
        CHECK(paths.fallback_file.view() == L"C:\\Program Files\\EqualizerAPO\\config\\vst2-compressor-voice.json");
    }

    return vst2comp::test::failures == 0 ? 0 : 1;
}
