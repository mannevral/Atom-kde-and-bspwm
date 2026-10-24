#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace AtomLava {
constexpr int count = 10;
struct Drop {
    float x, y, r;
};
inline float random(float seed) {
    float value = std::sin(seed * 12.9898f + 78.233f) * 43758.5453f;
    return value - std::floor(value);
}
inline float bounce(float time) {
    return 1.f - std::abs((time - 4.f * std::floor(time / 4.f)) - 2.f);
}
inline std::array<Drop, count> cluster(float seed, float phase, float x, float y, float width,
                                       float height) {
    float radius = std::min(230.f, std::min(width, height) * .30f);
    float cx = x + width * .5f, cy = y + height * .5f;
    std::array<Drop, count> result{};
    result[0] = {cx, cy, radius * .48f};
    float meanX = 0, meanY = 0;
    for (int i = 1; i < count; i++) {
        float k = seed * 971.f + i * 13.37f;
        float dx = bounce(phase * (.36f + .25f * random(k)) + random(k + 1.7f) * 4.f);
        float dy = bounce(phase * (.33f + .27f * random(k + 7.1f)) + random(k + 5.3f) * 4.f);
        result[i] = {dx, dy, radius * .24f};
        meanX += dx;
        meanY += dy;
    }
    meanX /= count - 1;
    meanY /= count - 1;
    float extent = 0;
    for (int i = 1; i < count; i++) {
        result[i].x -= meanX;
        result[i].y -= meanY;
        extent = std::max(extent, std::hypot(result[i].x, result[i].y));
    }
    // Recenter the moving field, then scale it as a whole. The mass stays at
    // the terminal center and every lobe remains joined to the central field.
    float scale = radius * .72f / std::max(1.f, extent);
    for (int i = 1; i < count; i++) {
        result[i].x = cx + result[i].x * scale;
        result[i].y = cy + result[i].y * scale;
    }
    return result;
}
inline Drop sample(float seed, float phase, float x, float y, float width, float height,
                   int index) {
    return cluster(seed, phase, x, y, width, height)[index];
}
} // namespace AtomLava
