#include "cinema_controls.h"
#include <cassert>
#include <cmath>
#include <limits>

static bool near(float a, float b) { return std::abs(a - b) < 0.00001f; }
int main() {
    constexpr float dist = 3.2f, width = 3.6f;
    const auto flat = cinema::mesh(dist, width, false);
    const auto curved = cinema::mesh(dist, width, true);
    for (int i = 0; i <= cinema::kSegments; ++i) {
        const int p = i * 10;
        assert(near(flat[p+2], -dist) && near(flat[p+7], -dist));
        assert(near(curved[p], curved[p+5]));
        assert(near(curved[p+2], curved[p+7]));
        assert(near(curved[p+1], -width * 9 / 32));
        assert(near(curved[p+6], width * 9 / 32));
        assert(near(curved[p+3], float(i) / cinema::kSegments));
        assert(near(curved[p+4], 1) && near(curved[p+9], 0));
        if (i) assert(curved[p] > curved[p-10]);
    }
    const int center = cinema::kSegments / 2 * 10;
    const int right = cinema::kSegments * 10;
    assert(near(curved[0], -width/2) && near(curved[right], width/2));
    assert(near(curved[center], 0) && near(curved[center+2], -dist));
    assert(curved[2] > curved[center+2] && near(curved[2], curved[right+2]));
    assert(near(cinema::strength(-1), 0) && near(cinema::strength(1), 0.08f));
    assert(near(cinema::strength(std::numeric_limits<float>::quiet_NaN()), 0.025f));
    assert(near(cinema::stickRate(0.2f), 0) && near(cinema::stickRate(-0.2f), 0));
    assert(near(cinema::stickRate(1), 0.03f) && near(cinema::stickRate(-1), -0.03f));
    assert(cinema::stickRate(0.5f) > 0 && cinema::stickRate(-0.5f) < 0);
}
