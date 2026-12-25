#include "check.hpp"
#include "vst2comp/vst2_abi.hpp"

#include <cstddef>

int main() {
    using namespace vst2comp::vst2;

    CHECK(kEffectMagic == 0x56737450);
    CHECK(fourcc('E', 'A', 'P', 'O') == 0x4541504F);
    CHECK(offsetof(AEffect, magic) == 0);
    CHECK(offsetof(AEffect, dispatcher) == 8);
    CHECK(offsetof(AEffect, process) == 16);
    CHECK(offsetof(AEffect, setParameter) == 24);
    CHECK(offsetof(AEffect, getParameter) == 32);
    CHECK(offsetof(AEffect, flags) == 56);
    CHECK(offsetof(AEffect, user) == 104);
    CHECK(offsetof(AEffect, uniqueID) == 112);
    CHECK(offsetof(AEffect, processReplacing) == 120);

    return vst2comp::test::failures == 0 ? 0 : 1;
}
