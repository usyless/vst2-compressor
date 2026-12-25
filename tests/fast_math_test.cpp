#include "check.hpp"
#include "vst2comp/fast_math.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

int main() {
    using namespace vst2comp::dsp;

    // 1. fast_log2 & linear_to_db accuracy across full audio range [-110 dB, +24 dB]
    float max_db_err = 0.0f;
    for (int db_step = -1100; db_step <= 240; ++db_step) {
        const float expected_db = static_cast<float>(db_step) * 0.1f;
        const float lin = std::pow(10.0f, expected_db / 20.0f);
        const float approx_db = linear_to_db(lin);
        const float err = std::fabs(approx_db - expected_db);
        max_db_err = std::max(err, max_db_err);
    }
    CHECK(max_db_err < 0.005f);

    // 2. db_to_linear accuracy across [-110 dB, +36 dB]
    float max_rel_err = 0.0f;
    for (int db_step = -1100; db_step <= 360; ++db_step) {
        const float db = static_cast<float>(db_step) * 0.1f;
        const float expected = std::pow(10.0f, db / 20.0f);
        const float approx = db_to_linear(db);
        const float rel_err = std::fabs(approx - expected) / expected;
        max_rel_err = std::max(rel_err, max_rel_err);
    }
    CHECK(max_rel_err < 0.0005f);

    // 3. power_to_db consistency with linear_to_db
    for (const float amp : {0.001f, 0.05f, 0.25f, 0.5f, 1.0f, 2.0f}) {
        const float from_amp = linear_to_db(amp);
        const float from_pow = power_to_db(amp * amp);
        CHECK(std::fabs(from_amp - from_pow) < 0.005f);
    }

    // 4. soft_clip_ceiling: bit-exact below 85% knee, strictly bounded above
    const float ceil_lin = db_to_linear(-0.5f);
    CHECK(soft_clip_ceiling(0.5f, ceil_lin) == 0.5f);
    CHECK(soft_clip_ceiling(-0.5f, ceil_lin) == -0.5f);
    CHECK(soft_clip_ceiling(0.0f, ceil_lin) == 0.0f);

    float prev = 0.0f;
    for (int i = 1; i <= 200; ++i) {
        const float x = static_cast<float>(i) * 0.1f;
        const float y = soft_clip_ceiling(x, ceil_lin);
        CHECK(y > prev); // strictly monotonic
        CHECK(y < ceil_lin);
        CHECK(std::fabs(soft_clip_ceiling(-x, ceil_lin) + y) < 1e-6f); // odd symmetry
        prev = y;
    }

    // 5. sanitize_sample handles NaN, Inf, -Inf, subnormals
    CHECK(sanitize_sample(std::numeric_limits<float>::quiet_NaN()) == 0.0f);
    CHECK(sanitize_sample(std::numeric_limits<float>::infinity()) == 0.0f);
    CHECK(sanitize_sample(-std::numeric_limits<float>::infinity()) == 0.0f);
    CHECK(sanitize_sample(1.0e-35f) == 0.0f);
    CHECK(sanitize_sample(0.25f) == 0.25f);

    return vst2comp::test::failures == 0 ? 0 : 1;
}
