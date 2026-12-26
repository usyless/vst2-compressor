# AGENTS.md

Guidelines for working in the `vst2-compressor` repository (C++23 Windows VST2 audio plugin for Equalizer APO).

## Shared Library (`usylibpp`)

- This project builds on [`usylibpp`](https://github.com/usyless/usylibpp) (currently `WIL`, `glaze`, and `usylibpp::strings`).
- Keep `USYLIBPP_ENABLE_*` CMake options minimal so the plugin DLL stays lean.
- If a task requires changes to `usylibpp`, or introduces reusable utilities that belong there, put them in `usylibpp` rather than duplicating them here, and commit and push them in `usylibpp`.

## Efficiency & Real-Time Audio Safety

- Optimize for maximum efficiency, minimal footprint, and zero audio glitches:
  - **Wait-free / lock-free audio thread**: `process` and `processReplacing` must be strictly lock-free, wait-free, allocation-free, and syscall-free, with zero latency (`initialDelay = 0`) and smoothed click-free parameter transitions.
  - **Lock-free communication**: Communicate between host, GUI, config watcher, and audio threads using lock-free atomics (such as `AtomicParamBank`) rather than mutexes whenever possible.
  - **Static & reused buffers**: Prefer static or fixed-capacity buffers (`std::array`, `usylibpp::strings::FixedString` / `FixedWString`, static instance pools, and pre-allocated I/O buffers) instead of dynamic heap allocations.
  - **Minimal dependencies**: Keep the VST2 ABI self-contained (`include/vst2comp/vst2_abi.hpp`) with no external Steinberg VST SDK or heavy UI frameworks. Link static MSVCRT (`/MT`) so `vst2-compressor.dll` has no external runtime DLL dependencies.
  - **Zero headless UI overhead**: Keep the editor GUI strictly lightweight native Win32 controls created lazily on `effEditOpen` and destroyed on `effEditClose` — never initialize UI/GDI state in `DllMain` or audio-only instances (`audiodg.exe`).
- Never trade away correctness for micro-optimizations: maintain strict **thread safety**, **ABI compliance**, and **absence of undefined behavior** when reusing buffers or working with low-level memory and Win32 APIs.

## Build & Compiler Optimizations

- Target **C++23** using `clang-cl` + `lld-link` + Ninja in `Release` mode with full native CPU architecture optimizations (`VST2COMP_NATIVE_ARCH=ON`: `-O3`, `-march=native`, `-mtune=native`, ThinLTO).
- Keep `VST2COMP_WARNINGS_AS_ERRORS=ON` (`/W4 /WX -Wextra -Wshadow -Wconversion -Wdouble-promotion`) and fix all warnings cleanly at the source.

## Static Analysis (`clang-tidy`) & Testing

- After C/C++ edits, build, run tests, and run `clang-tidy` (configured in `.clang-tidy` with `WarningsAsErrors: '*'`):
  - `ctest --test-dir build --output-on-failure`
  - `cmake --build build --target clang-tidy`
- Ensure zero `clang-tidy` warnings. Only use narrowly scoped `NOLINT(<specific-check>)` comments for verified-safe exceptions (such as Windows API struct interop or deliberate performance choices) — never blanket suppressions.
- Make sure any new `.cpp` translation units are included in both the plugin target and the `clang-tidy` target in `CMakeLists.txt`.

## Versioning, Documentation & Git Workflow

- **Version**: Bump `VERSION` only in `project(vst2-compressor VERSION ...)` in `CMakeLists.txt` (generated into `vst2comp_version.h`).
- **README**: Keep `README.md` accurate and up to date whenever features, parameters, UI, or build steps change.
- **Commits**: Commit and push at the end of completed stages once builds, tests, and `clang-tidy` pass.
