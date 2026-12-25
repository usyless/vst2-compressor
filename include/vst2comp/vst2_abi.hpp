#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace vst2comp::vst2 {

[[nodiscard]] constexpr int32_t fourcc(char a, char b, char c, char d) noexcept {
    const uint32_t bits = (static_cast<uint32_t>(static_cast<uint8_t>(a)) << 24u) |
                          (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 16u) |
                          (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 8u) |
                          static_cast<uint32_t>(static_cast<uint8_t>(d));
    return static_cast<int32_t>(bits);
}

inline constexpr int32_t kEffectMagic = fourcc('V', 's', 't', 'P');
inline constexpr int32_t kVstVersion2400 = 2400;

// AEffect::flags bitmask values
inline constexpr int32_t kEffFlagsHasEditor = static_cast<int32_t>(1u << 0u);
inline constexpr int32_t kEffFlagsCanReplacing = static_cast<int32_t>(1u << 4u);
inline constexpr int32_t kEffFlagsProgramChunks = static_cast<int32_t>(1u << 5u);
inline constexpr int32_t kEffFlagsIsSynth = static_cast<int32_t>(1u << 8u);

// Host -> plugin dispatcher opcodes (matching VST 2.4 & Equalizer APO)
enum class EffOpcode : uint8_t {
    Open = 0,
    Close = 1,
    SetProgram = 2,
    GetProgram = 3,
    SetProgramName = 4,
    GetProgramName = 5,
    GetParamLabel = 6,
    GetParamDisplay = 7,
    GetParamName = 8,
    SetSampleRate = 10,
    SetBlockSize = 11,
    MainsChanged = 12,
    EditGetRect = 13,
    EditOpen = 14,
    EditClose = 15,
    EditIdle = 19,
    EditTop = 20,
    Identify = 22,
    GetChunk = 23,
    SetChunk = 24,
    ProcessEvents = 25,
    CanBeAutomated = 26,
    GetProgramNameIndexed = 29,
    GetPlugCategory = 35,
    GetEffectName = 45,
    GetVendorString = 47,
    GetProductString = 48,
    GetVendorVersion = 49,
    CanDo = 51,
    Idle = 53,
    GetParameterProperties = 56,
    GetVstVersion = 58,
    BeginSetProgram = 67,
    EndSetProgram = 68,
    StartProcess = 71,
    StopProcess = 72,
};

// Plugin -> host audioMaster callback opcodes
enum class HostOpcode : uint8_t {
    Automate = 0,
    Version = 1,
    CurrentId = 2,
    Idle = 3,
    PinConnected = 4,
    GetSampleRate = 16,
    GetBlockSize = 17,
    WillReplaceOrAccumulate = 22,
    GetCurrentProcessLevel = 23,
    CanDo = 37,
    UpdateDisplay = 42,
};

enum class PlugCategory : uint8_t {
    Unknown = 0,
    Effect = 1,
    Synth = 2,
    Analysis = 3,
    Mastering = 4,
};

struct VstRect {
    int16_t top = 0;
    int16_t left = 0;
    int16_t bottom = 0;
    int16_t right = 0;
};

struct AEffect;

using AudioMasterCallback = intptr_t (*)(AEffect* effect, int32_t opcode, int32_t index,
                                         intptr_t value, void* ptr, float opt);
using DispatcherProc = intptr_t (*)(AEffect* effect, int32_t opcode, int32_t index,
                                    intptr_t value, void* ptr, float opt);
using ProcessProc = void (*)(AEffect* effect, float** inputs, float** outputs, int32_t sampleFrames);
using ProcessDoubleProc = void (*)(AEffect* effect, double** inputs, double** outputs, int32_t sampleFrames);
using SetParameterProc = void (*)(AEffect* effect, int32_t index, float value);
using GetParameterProc = float (*)(AEffect* effect, int32_t index);

// C-compatible VST 2.4 AEffect ABI struct (matches Equalizer APO's aeffectx.h)
struct AEffect {
    int32_t magic = kEffectMagic;
    DispatcherProc dispatcher = nullptr;
    ProcessProc process = nullptr;
    SetParameterProc setParameter = nullptr;
    GetParameterProc getParameter = nullptr;
    int32_t numPrograms = 0;
    int32_t numParams = 0;
    int32_t numInputs = 2;
    int32_t numOutputs = 2;
    int32_t flags = kEffFlagsCanReplacing;
    void* resvd1 = nullptr;
    void* resvd2 = nullptr;
    int32_t initialDelay = 0;
    int32_t realQualities = 0;
    int32_t offQualities = 0;
    float ioRatio = 1.0f;
    void* object = nullptr;
    void* user = nullptr;
    int32_t uniqueID = 0;
    int32_t version = 0;
    ProcessProc processReplacing = nullptr;
    ProcessDoubleProc processDoubleReplacing = nullptr;
    std::array<char, 56> future{};
};

static_assert(std::is_standard_layout_v<AEffect>, "AEffect must be standard-layout for C ABI");
#if defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__)
static_assert(offsetof(AEffect, magic) == 0);
static_assert(offsetof(AEffect, dispatcher) == 8);
static_assert(offsetof(AEffect, process) == 16);
static_assert(offsetof(AEffect, setParameter) == 24);
static_assert(offsetof(AEffect, getParameter) == 32);
static_assert(offsetof(AEffect, numPrograms) == 40);
static_assert(offsetof(AEffect, numParams) == 44);
static_assert(offsetof(AEffect, numInputs) == 48);
static_assert(offsetof(AEffect, numOutputs) == 52);
static_assert(offsetof(AEffect, flags) == 56);
static_assert(offsetof(AEffect, resvd1) == 64);
static_assert(offsetof(AEffect, resvd2) == 72);
static_assert(offsetof(AEffect, initialDelay) == 80);
static_assert(offsetof(AEffect, realQualities) == 84);
static_assert(offsetof(AEffect, offQualities) == 88);
static_assert(offsetof(AEffect, ioRatio) == 92);
static_assert(offsetof(AEffect, object) == 96);
static_assert(offsetof(AEffect, user) == 104);
static_assert(offsetof(AEffect, uniqueID) == 112);
static_assert(offsetof(AEffect, version) == 116);
static_assert(offsetof(AEffect, processReplacing) == 120);
static_assert(offsetof(AEffect, processDoubleReplacing) == 128);
static_assert(sizeof(AEffect) == 192);
#endif

} // namespace vst2comp::vst2
