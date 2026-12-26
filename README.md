<h1 align="center">vst2-compressor</h1>
<h3 align="center">Zero-Latency, Lock-Free VST2 Audio Compressor for Equalizer APO</h3>

> [!IMPORTANT]
> **Notice: This entire application, architecture, and codebase is 100% AI-generated.**

A minimal, high-efficiency 64-bit Windows **VST2** audio compressor written in **C++23** using [`usylibpp`](https://github.com/usyless/usylibpp) (with `glaze` and `WIL`), designed specifically for system-wide leveling in **Equalizer APO** — evening out dynamic range for quiet/late-night listening or balancing speakers of wildly different volumes in voice calls.

- **Minimal Native Win32 GUI**: Click **Open panel** in Equalizer APO's Configuration Editor to tune every parameter with plain native Win32 controls (preset dropdown, checkboxes, horizontal sliders, and direct numeric inputs) — zero external UI frameworks, zero runtime DLL dependencies (static `/MT`), and lazily instantiated only when the panel is open (zero UI overhead in `audiodg.exe`).
- **Zero-Latency & Real-Time Safe**: `0` samples of latency (`initialDelay = 0`), zero heap allocations, zero mutexes/locks, and zero syscalls on the audio thread (`~1200x` realtime / `<0.1%` of one CPU core at 48 kHz stereo).
- **Sidecar JSON Config with Live Hot-Reload**: Edit `vst2-compressor.json` in any text editor while listening or in a call and hear changes apply smoothly within ~50 ms with zero clicks or dropouts.
- **Built-In Presets**: Ready-to-use `balanced`, `quiet_listening`, `voice_call`, and `gentle_leveler` presets.
- **Native CPU Optimizations**: Built with `clang-cl` + `lld-link` (`-O3`, `-march=native`, `-mtune=native`, ThinLTO) to emit AVX-512 / AVX2 / FMA instructions tailored to your CPU.

---

## Installation (Equalizer APO)

1. Build the plugin (or take `vst2-compressor.dll` and `vst2-compressor.json` from `build/bin/`).
2. Copy `vst2-compressor.dll` into Equalizer APO's `VSTPlugins` folder (typically `C:\Program Files\EqualizerAPO\VSTPlugins\`).
3. Copy `vst2-compressor.json` into **either**:
   - `C:\Program Files\EqualizerAPO\VSTPlugins\vst2-compressor.json` *(primary — next to the DLL)*, **or**
   - `C:\Program Files\EqualizerAPO\config\vst2-compressor.json` *(fallback — Equalizer APO's config folder, which is user-editable without admin prompts)*.
4. Add the plugin in Equalizer APO's `config.txt` (or via **Configuration Editor → + → Plugins → VST plugin**):
   ```text
   VSTPlugin: Library vst2-compressor.dll
   ```
5. Optionally click **Open panel** in Equalizer APO's Configuration Editor to pick a preset and adjust sliders or type exact numbers directly (enable **Apply automatically** to hear changes live).

> [!TIP]
> **Multiple independent instances**: Because the sidecar filename matches the DLL stem (`<dll_stem>.json`), you can copy and rename the DLL — e.g., `vst2-compressor-voice.dll` + `vst2-compressor-voice.json` for a virtual voice-call device and `vst2-compressor-night.dll` + `vst2-compressor-night.json` for speakers.

> [!NOTE]
> Equalizer APO runs audio processing inside `audiodg.exe` (`NT AUTHORITY\LOCAL SERVICE`). Both `EqualizerAPO\VSTPlugins\` and `EqualizerAPO\config\` are readable by `LOCAL SERVICE` by default.

---

## Sidecar JSON Configuration

On startup (and whenever saved on disk while `hot_reload` is `true`), the plugin searches in order:
1. `<dll_dir>\<dll_stem>.json` (takes priority if present)
2. `<parent_of_dll_dir>\config\<dll_stem>.json` (e.g. `EqualizerAPO\config\vst2-compressor.json`)

If neither file exists, the plugin runs cleanly with the built-in `balanced` defaults. If you save a malformed JSON file mid-edit, the previous valid settings stay active untouched.

### Full Example (`vst2-compressor.json`)

```json
{
  "preset": "balanced",
  "hot_reload": true,
  "enabled": true,
  "threshold_db": -24.0,
  "ratio": 4.0,
  "knee_db": 6.0,
  "attack_ms": 10.0,
  "release_ms": 150.0,
  "makeup_gain_db": 0.0,
  "auto_makeup": true,
  "rms_window_ms": 10.0,
  "sidechain_hpf_hz": 80.0,
  "mix": 1.0,
  "output_ceiling_db": -0.5
}
```

### Minimal Preset Configs

All fields are optional — any omitted field inherits from `"preset"`, so minimal configs work cleanly:

**Voice Calls (Discord / Teams / Zoom):**
```json
{
  "preset": "voice_call"
}
```

**Quiet / Late-Night Listening (movies & games at low volume):**
```json
{
  "preset": "quiet_listening"
}
```

**Preset + Single Tweaks:**
```json
{
  "preset": "quiet_listening",
  "threshold_db": -35.0,
  "output_ceiling_db": -1.5
}
```

### Parameter Reference

| JSON Key | VST2 Param Name | Range | Default | Description |
| :--- | :--- | :--- | :--- | :--- |
| `preset` | *(Program 0–3)* | `balanced`, `quiet_listening`, `voice_call`, `gentle_leveler` | `"balanced"` | Base preset applied before any explicit field overrides. |
| `hot_reload` | — | `true` / `false` | `true` | Watches the sidecar directory with zero idle CPU and reloads on file save. |
| `enabled` | `Enabled` | `true` / `false` | `true` | Smooth, click-free bypass toggle. |
| `threshold_db` | `Threshold` | `-60.0` to `0.0` dB | `-24.0` | Level above which compression engages. Lower = stronger leveling. |
| `ratio` | `Ratio` | `1.0` to `20.0` | `4.0` | Compression ratio (`4.0` = 4:1; `1.0` = no compression). |
| `knee_db` | `Knee` | `0.0` to `24.0` dB | `6.0` | Soft-knee transition width around threshold for transparent onset. |
| `attack_ms` | `Attack` | `0.1` to `200.0` ms | `10.0` | How quickly gain reduction engages on loud peaks. |
| `release_ms` | `Release` | `10.0` to `2000.0` ms | `150.0` | How quickly gain recovers after loud audio subsides. |
| `makeup_gain_db` | `Makeup` | `-24.0` to `+36.0` dB | `0.0` | Manual output gain trim (added on top of `auto_makeup` if enabled). |
| `auto_makeup` | `AutoMakeup` | `true` / `false` | `true` | Automatically compensates loudness (`0.5 * |threshold| * (1 - 1/ratio)`, capped at `+24 dB`) so quiet sounds rise as loud peaks are tamed. |
| `rms_window_ms` | `RmsMs` | `0.0` to `100.0` ms | `10.0` | Loudness detector window (`0` = pure peak detection; `10–20 ms` = smooth RMS leveling). |
| `sidechain_hpf_hz` | `ScHpfHz` | `0.0` to `300.0` Hz | `80.0` | High-pass filter on the detector path only (`0` = off) so deep bass rumbles / desk bumps do not pump voices or dialogue. |
| `mix` | `Mix` | `0.0` to `1.0` | `1.0` | Parallel dry/wet blend (`1.0` = 100% compressed). |
| `output_ceiling_db` | `Ceiling` | `-12.0` to `0.0` dB | `-0.5` | Transparent $C^1$ soft output ceiling that prevents digital clipping into Windows WASAPI. |

### Built-In Presets

| Preset | Threshold | Ratio | Knee | Attack / Release | RMS | Sidechain HPF | Ceiling | Best For |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| `balanced` | `-24 dB` | `4.0:1` | `6 dB` | `10 / 150 ms` | `10 ms` | `80 Hz` | `-0.5 dB` | General everyday desktop audio |
| `quiet_listening` | `-32 dB` | `5.0:1` | `10 dB` | `8 / 220 ms` | `15 ms` | `90 Hz` | `-1.0 dB` | Late-night movies, games, quiet speakers |
| `voice_call` | `-28 dB` | `6.0:1` | `8 dB` | `5 / 180 ms` | `12 ms` | `100 Hz` | `-0.5 dB` | Evening out quiet & loud friends in Discord/calls |
| `gentle_leveler` | `-20 dB` | `2.5:1` | `8 dB` | `15 / 200 ms` | `20 ms` | `80 Hz` | `-0.5 dB` | Subtle always-on leveling with minimal coloration |

### Optional Inline `config.txt` Parameter Overrides

Because the plugin exposes standard VST2 normalized `[0.0, 1.0]` parameters without binary chunks (`effFlagsProgramChunks` is off), Equalizer APO's `config.txt` parameter syntax also works directly if you prefer inline overrides:

```text
VSTPlugin: Library vst2-compressor.dll Threshold 0.533 Ratio 0.263
```

---

## Architecture & Performance

- **Minimal Self-Contained VST2 ABI (`include/vst2comp/vst2_abi.hpp`)**: No external Steinberg VST SDK required; `static_assert`s verify every `AEffect` field offset on x64 against Equalizer APO's `aeffectx.h`.
- **Native Win32 Editor (`include/vst2comp/editor.hpp`, `src/editor.cpp`)**: Hosts plain Win32 child controls (`COMBOBOX`, `BUTTON` checkboxes, `msctls_trackbar32` sliders, and subclassed `EDIT` boxes with Enter/Escape handling) inside the host's `HWND` from `effEditOpen`, notifying Equalizer APO via `audioMasterAutomate` and syncing via `AtomicParamBank::revision()`. Zero windows or GDI objects are created when running headless in `audiodg.exe`.
- **Static Instance Pool (`src/vst2_plugin.cpp`)**: Up to 16 simultaneous stereo instances live in a static lock-free atomic slot pool (Equalizer APO instantiates 1 for stereo and up to 4 for 7.1 surround) — zero `new`/`malloc` even during plugin creation.
- **Wait-Free Audio Thread (`include/vst2comp/params.hpp`, `include/vst2comp/compressor.hpp`)**:
  - Parameters are published via a cache-line-aligned `AtomicParamBank` (`std::array<std::atomic<float>, 12>` + `std::atomic<uint32_t> revision`).
  - Steady-state `processReplacing` performs a single `memory_order_acquire` atomic load per audio block, followed by a branchless-friendly stereo-linked DSP loop using IEEE-754 fast `log2`/`exp2` approximations (`< 0.005 dB` error), scoped SSE FTZ/DAZ denormal protection, and NaN/Inf input sanitization.
  - All gain/mix/bypass transitions are smoothed (~15 ms exponential ramp) so live config reloads never click.
- **Zero-Idle-CPU Hot Reload (`include/vst2comp/config_watcher.hpp`)**: A low-priority Win32 background thread blocks on `FindFirstChangeNotificationW` + a stop event (0% CPU when idle), reads into a pre-allocated 8 KB static buffer, parses with `glaze`, and publishes atomically. Only active during audio processing (`effStartProcess`–`effStopProcess`), so inspecting the plugin in Equalizer APO's Configuration Editor spawns no background threads.

---

## Building & Testing

### Prerequisites (Windows x64)
- **LLVM / Clang (`clang-cl`, `lld-link`, `clang-tidy`)** and **MSVC SDK/CRT** (or MSVC `cl.exe`)
- **CMake ≥ 3.31** and **Ninja**
- Internet access on first configure to fetch [`usylibpp`](https://github.com/usyless/usylibpp) (`WIL` + `glaze`) via CMake `FetchContent`

### Build (Recommended: `clang-cl` + `lld-link` + Native CPU Arch)

From a Visual Studio / LLVM developer shell (with `clang-cl`, `lld-link`, `cmake`, and `ninja` on `PATH`):

```bat
cmake -S . -B build -G Ninja ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_C_COMPILER=clang-cl ^
  -DCMAKE_CXX_COMPILER=clang-cl ^
  -DCMAKE_LINKER=lld-link ^
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build --parallel
```

Build outputs are placed in `build/bin/`:
- `build/bin/vst2-compressor.dll`
- `build/bin/vst2-compressor.json`

### CMake Options

| Option | Default | Description |
| :--- | :---: | :--- |
| `VST2COMP_NATIVE_ARCH` | `ON` | Enables `-march=native -mtune=native` on `clang-cl` (`/arch:AVX512` on MSVC `cl`). Turn `OFF` for portable x86-64 builds. |
| `VST2COMP_USE_INTERPROCEDURAL_OPTIMIZATION` | `ON` | Enables LTO / ThinLTO / LTCG. |
| `VST2COMP_USE_STATIC_MSVCRT` | `ON` | Links static `/MT` CRT so the DLL has zero external runtime dependencies. |
| `VST2COMP_WARNINGS_AS_ERRORS` | `ON` | Compiles project targets with `/W4 /WX -Wextra -Wshadow -Wconversion -Wdouble-promotion`. |
| `VST2COMP_BUILD_TESTS` | `ON` | Builds the CTest unit and integration test suite. |

### Run Tests & `clang-tidy`

```bat
ctest --test-dir build --output-on-failure
cmake --build build --target clang-tidy
```

The test suite covers:
- `vst2_abi_test` — compile-time and runtime verification of x64 `AEffect` offsets and magic values.
- `fast_math_test` — accuracy of `fast_log2`/`fast_exp2`/`linear_to_db`/`db_to_linear`, soft-ceiling monotonicity, and NaN/Inf/subnormal sanitization.
- `compressor_test` — unity passthrough, steady-state ratio accuracy, soft-knee curve, stereo linking, voice-call dynamic range leveling, sidechain HPF rumble rejection, output ceiling limiting, NaN resilience, lock-free parameter bank, and throughput benchmark.
- `config_test` — preset loading, partial overrides, clamping, malformed JSON recovery, and DLL/Equalizer APO path resolution.
- `vst2_host_test` — loads the compiled `vst2-compressor.dll` via `LoadLibraryW` + `GetProcAddress("VSTPluginMain")`, runs the full Equalizer APO lifecycle, exercises the Win32 editor GUI (presets, sliders, number inputs, checkboxes, invalid input revert, and `effEditIdle` sync), verifies 4-instance surround pooling, and tests live sidecar JSON hot-reload during audio processing.

---

## License

MIT License — see [LICENSE](LICENSE).
