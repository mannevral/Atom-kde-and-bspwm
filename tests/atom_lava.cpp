#include "../atom/lava.hpp"
#include <cassert>
#include <cmath>
int main() {
    for (auto [width, height] : {std::pair<float, float>{600, 720}, {1200, 360}, {200, 900}}) {
        for (float seed : {.13f, .68f, .91f})
            for (int frame = 0; frame < 120; frame++)
                for (int i = 0; i < AtomLava::count; i++) {
                    float phase = frame * .1f;
                    auto d = AtomLava::sample(seed, phase, 0, 0, width, height, i);
                    assert(std::isfinite(d.x) && std::isfinite(d.y) && d.r > 0);
                    assert(d.x >= d.r && d.x <= width - d.r);
                    assert(d.y >= d.r && d.y <= height - d.r);
                    auto moved = AtomLava::sample(seed, phase, 310, -120, width, height, i);
                    assert(std::abs(moved.x - d.x - 310) < .001);
                    assert(std::abs(moved.y - d.y + 120) < .001);
                }
    }
}
