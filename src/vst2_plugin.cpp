#include "vst2comp/vst2_abi.hpp"

#include <windows.h>

namespace {

using namespace vst2comp::vst2;

intptr_t dispatcher_stub(AEffect* /*effect*/, int32_t opcode, int32_t /*index*/,
                         intptr_t /*value*/, void* ptr, float /*opt*/) noexcept {
    static VstRect kEmptyRect{.top = 0, .left = 0, .bottom = 0, .right = 0};
    if (opcode < 0 || opcode > 255) {
        return 0;
    }
    switch (static_cast<EffOpcode>(opcode)) {
        case EffOpcode::GetVstVersion:
            return kVstVersion2400;
        case EffOpcode::GetPlugCategory:
            return static_cast<intptr_t>(PlugCategory::Effect);
        case EffOpcode::EditGetRect:
            if (ptr != nullptr) {
                *static_cast<VstRect**>(ptr) = &kEmptyRect;
            }
            return 1;
        default:
            return 0;
    }
}

void process_stub(AEffect* /*effect*/, float** /*inputs*/, float** /*outputs*/, int32_t /*sampleFrames*/) noexcept {}

void set_parameter_stub(AEffect* /*effect*/, int32_t /*index*/, float /*value*/) noexcept {}

float get_parameter_stub(AEffect* /*effect*/, int32_t /*index*/) noexcept {
    return 0.0f;
}

} // namespace

extern "C" vst2comp::vst2::AEffect* VSTPluginMain(vst2comp::vst2::AudioMasterCallback /*audioMaster*/) {
    static AEffect kStubEffect{}; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
    kStubEffect.magic = kEffectMagic;
    kStubEffect.dispatcher = &dispatcher_stub;
    kStubEffect.process = &process_stub;
    kStubEffect.processReplacing = &process_stub;
    kStubEffect.setParameter = &set_parameter_stub;
    kStubEffect.getParameter = &get_parameter_stub;
    kStubEffect.numPrograms = 1;
    kStubEffect.numParams = 0;
    kStubEffect.numInputs = 2;
    kStubEffect.numOutputs = 2;
    kStubEffect.flags = kEffFlagsCanReplacing;
    kStubEffect.uniqueID = fourcc('U', 'C', 'M', 'P');
    kStubEffect.version = 100;
    return &kStubEffect;
}
