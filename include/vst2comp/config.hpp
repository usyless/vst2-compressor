#pragma once

#include "vst2comp/params.hpp"

#include <windows.h>
#include <wil/resource.h>

#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include <glaze/glaze.hpp>
#include <usylibpp/strings.hpp>

namespace vst2comp {

inline constexpr size_t kMaxConfigFileBytes = 8192;
inline constexpr size_t kMaxPathChars = 512;

using FixedPathW = usylibpp::strings::FixedWString<kMaxPathChars>;
using ConfigReadBuffer = std::array<char, kMaxConfigFileBytes>;

/// JSON schema for the sidecar config file (all fields optional so minimal preset configs work).
struct SidecarConfigJson {
    std::optional<std::string_view> preset;
    std::optional<bool> hot_reload;
    std::optional<bool> enabled;
    std::optional<float> threshold_db;
    std::optional<float> ratio;
    std::optional<float> knee_db;
    std::optional<float> attack_ms;
    std::optional<float> release_ms;
    std::optional<float> makeup_gain_db;
    std::optional<bool> auto_makeup;
    std::optional<float> rms_window_ms;
    std::optional<float> sidechain_hpf_hz;
    std::optional<float> mix;
    std::optional<float> output_ceiling_db;
};

struct LoadedSidecarConfig {
    CompressorParams params{};
    PresetId preset = PresetId::Balanced;
    bool hot_reload = true;
};

struct SidecarPathCandidates {
    FixedPathW primary_dir;   // <dll_dir>
    FixedPathW primary_file;  // <dll_dir>\<dll_stem>.json
    FixedPathW fallback_dir;  // <parent_of_dll_dir>\config
    FixedPathW fallback_file; // <parent_of_dll_dir>\config\<dll_stem>.json
    bool has_primary = false;
    bool has_fallback = false;
};

[[nodiscard]] inline bool ascii_iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        const auto ca = static_cast<unsigned char>(a[i]);
        const auto cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline PresetId parse_preset_name(std::string_view name) noexcept {
    for (size_t i = 0; i < kPresetCount; ++i) {
        if (ascii_iequals(name, kPresets[i].key) || ascii_iequals(name, kPresets[i].display_name)) {
            return static_cast<PresetId>(i);
        }
    }
    return PresetId::Balanced;
}

/// Parses sidecar JSON text (zero heap allocations for normal configs) into LoadedSidecarConfig.
/// Returns false on malformed JSON without modifying `out`.
[[nodiscard]] inline bool parse_sidecar_json(std::string_view json_text,
                                             LoadedSidecarConfig& out,
                                             glz::context& ctx) noexcept {
    constexpr auto kReadOpts = glz::opts{.error_on_unknown_keys = false};
    SidecarConfigJson parsed{};
    const auto err = glz::read<kReadOpts>(parsed, json_text, ctx);
    if (err) {
        return false;
    }

    const PresetId preset = parsed.preset.has_value() ? parse_preset_name(*parsed.preset) : PresetId::Balanced;
    CompressorParams params = kPresets[static_cast<size_t>(preset)].params;

    if (parsed.enabled.has_value()) {
        params.enabled = *parsed.enabled;
    }
    if (parsed.threshold_db.has_value()) {
        params.threshold_db = *parsed.threshold_db;
    }
    if (parsed.ratio.has_value()) {
        params.ratio = *parsed.ratio;
    }
    if (parsed.knee_db.has_value()) {
        params.knee_db = *parsed.knee_db;
    }
    if (parsed.attack_ms.has_value()) {
        params.attack_ms = *parsed.attack_ms;
    }
    if (parsed.release_ms.has_value()) {
        params.release_ms = *parsed.release_ms;
    }
    if (parsed.makeup_gain_db.has_value()) {
        params.makeup_gain_db = *parsed.makeup_gain_db;
    }
    if (parsed.auto_makeup.has_value()) {
        params.auto_makeup = *parsed.auto_makeup;
    }
    if (parsed.rms_window_ms.has_value()) {
        params.rms_window_ms = *parsed.rms_window_ms;
    }
    if (parsed.sidechain_hpf_hz.has_value()) {
        params.sidechain_hpf_hz = *parsed.sidechain_hpf_hz;
    }
    if (parsed.mix.has_value()) {
        params.mix = *parsed.mix;
    }
    if (parsed.output_ceiling_db.has_value()) {
        params.output_ceiling_db = *parsed.output_ceiling_db;
    }
    params.clamp();

    out.params = params;
    out.preset = preset;
    out.hot_reload = parsed.hot_reload.value_or(true);
    return true;
}

/// Computes primary (<dll_dir>\<stem>.json) and Equalizer APO fallback (<parent>\config\<stem>.json) paths
/// using fixed-capacity stack strings with zero heap allocations.
[[nodiscard]] inline SidecarPathCandidates resolve_sidecar_candidates(std::wstring_view dll_path) noexcept {
    SidecarPathCandidates out{};
    if (dll_path.empty()) {
        return out;
    }

    const size_t sep = dll_path.find_last_of(L"\\/");
    if (sep == std::wstring_view::npos || sep == 0) {
        return out;
    }

    const std::wstring_view dll_dir = dll_path.substr(0, sep);
    const std::wstring_view file_name = dll_path.substr(sep + 1);
    const size_t dot = file_name.find_last_of(L'.');
    const std::wstring_view stem = (dot != std::wstring_view::npos && dot > 0) ? file_name.substr(0, dot) : file_name;
    if (stem.empty()) {
        return out;
    }

    constexpr std::wstring_view kJsonExt = L".json";
    if (dll_dir.size() + 1 + stem.size() + kJsonExt.size() <= FixedPathW::capacity()) {
        out.primary_dir.assign(dll_dir);
        out.primary_file.assign(dll_dir, L'\\', stem, kJsonExt);
        out.has_primary = true;
    }

    // Fallback: sibling "config" directory (matches Equalizer APO's VSTPlugins\..\config\)
    const size_t parent_sep = dll_dir.find_last_of(L"\\/");
    if (parent_sep != std::wstring_view::npos && parent_sep > 0) {
        const std::wstring_view parent_dir = dll_dir.substr(0, parent_sep);
        constexpr std::wstring_view kConfigSubdir = L"\\config";
        if (parent_dir.size() + kConfigSubdir.size() + 1 + stem.size() + kJsonExt.size() <= FixedPathW::capacity()) {
            out.fallback_dir.assign(parent_dir, kConfigSubdir);
            out.fallback_file.assign(parent_dir, kConfigSubdir, L'\\', stem, kJsonExt);
            out.has_fallback = true;
        }
    }

    return out;
}

[[nodiscard]] inline SidecarPathCandidates resolve_sidecar_candidates_from_module(HMODULE module_handle) noexcept {
    std::array<wchar_t, kMaxPathChars> buf{};
    if (module_handle == nullptr) {
        return {};
    }
    const DWORD len = GetModuleFileNameW(module_handle, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0 || len >= buf.size()) {
        return {};
    }
    return resolve_sidecar_candidates(std::wstring_view{buf.data(), len});
}

struct FileStamp {
    uint64_t write_time = 0;
    uint64_t file_size = 0;
    bool exists = false;

    [[nodiscard]] bool operator==(const FileStamp&) const noexcept = default;
};

[[nodiscard]] inline FileStamp query_file_stamp(const wchar_t* path) noexcept {
    FileStamp stamp{};
    if (path == nullptr || path[0] == L'\0') {
        return stamp;
    }
    WIN32_FILE_ATTRIBUTE_DATA attrs{};
    if (GetFileAttributesExW(path, GetFileExInfoStandard, &attrs) == 0) {
        return stamp;
    }
    if ((attrs.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return stamp;
    }
    stamp.write_time = (static_cast<uint64_t>(attrs.ftLastWriteTime.dwHighDateTime) << 32u) |
                       static_cast<uint64_t>(attrs.ftLastWriteTime.dwLowDateTime);
    stamp.file_size = (static_cast<uint64_t>(attrs.nFileSizeHigh) << 32u) |
                      static_cast<uint64_t>(attrs.nFileSizeLow);
    stamp.exists = true;
    return stamp;
}

[[nodiscard]] inline bool directory_exists(const wchar_t* path) noexcept {
    if (path == nullptr || path[0] == L'\0') {
        return false;
    }
    const DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

/// Reads a UTF-8 config file into a caller-supplied static buffer with zero heap allocations.
[[nodiscard]] inline bool read_file_into_buffer(const wchar_t* path,
                                                ConfigReadBuffer& buffer,
                                                size_t& out_size) noexcept {
    out_size = 0;
    if (path == nullptr || path[0] == L'\0') {
        return false;
    }
    const wil::unique_hfile handle{CreateFileW(
        path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (!handle) {
        return false;
    }

    LARGE_INTEGER file_size{};
    if (GetFileSizeEx(handle.get(), &file_size) == 0 || file_size.QuadPart < 0 ||
        static_cast<uint64_t>(file_size.QuadPart) > buffer.size()) {
        return false;
    }

    const auto to_read = static_cast<DWORD>(file_size.QuadPart);
    DWORD total_read = 0;
    while (total_read < to_read) {
        DWORD chunk = 0;
        if (ReadFile(handle.get(), buffer.data() + total_read, to_read - total_read, &chunk, nullptr) == 0) {
            return false;
        }
        if (chunk == 0) {
            break;
        }
        total_read += chunk;
    }

    out_size = total_read;
    return true;
}

/// Selects the active config file (primary next to DLL takes precedence over Equalizer APO config\ fallback).
[[nodiscard]] inline const wchar_t* select_active_config_file(const SidecarPathCandidates& candidates,
                                                              FileStamp& out_stamp) noexcept {
    if (candidates.has_primary) {
        const FileStamp primary_stamp = query_file_stamp(candidates.primary_file.c_str());
        if (primary_stamp.exists) {
            out_stamp = primary_stamp;
            return candidates.primary_file.c_str();
        }
    }
    if (candidates.has_fallback) {
        const FileStamp fallback_stamp = query_file_stamp(candidates.fallback_file.c_str());
        if (fallback_stamp.exists) {
            out_stamp = fallback_stamp;
            return candidates.fallback_file.c_str();
        }
    }
    out_stamp = {};
    return nullptr;
}

[[nodiscard]] inline bool load_sidecar_config_from_candidates(const SidecarPathCandidates& candidates,
                                                              ConfigReadBuffer& buffer,
                                                              glz::context& ctx,
                                                              LoadedSidecarConfig& out,
                                                              FileStamp* out_stamp = nullptr) noexcept {
    FileStamp stamp{};
    const wchar_t* active_path = select_active_config_file(candidates, stamp);
    if (active_path == nullptr) {
        if (out_stamp != nullptr) {
            *out_stamp = {};
        }
        return false;
    }

    size_t bytes_read = 0;
    if (!read_file_into_buffer(active_path, buffer, bytes_read)) {
        return false;
    }

    // Strip optional UTF-8 BOM
    std::string_view text{buffer.data(), bytes_read};
    if (text.size() >= 3 && static_cast<uint8_t>(text[0]) == 0xEFu &&
        static_cast<uint8_t>(text[1]) == 0xBBu && static_cast<uint8_t>(text[2]) == 0xBFu) {
        text.remove_prefix(3);
    }

    if (!parse_sidecar_json(text, out, ctx)) {
        return false;
    }
    if (out_stamp != nullptr) {
        *out_stamp = stamp;
    }
    return true;
}

} // namespace vst2comp
