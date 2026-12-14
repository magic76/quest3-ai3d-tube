#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace cinema {
constexpr int kSegments = 32;
constexpr int kVertexCount = (kSegments + 1) * 2;
using Mesh = std::array<float, kVertexCount * 5>;

inline float strength(float value) {
    return std::isfinite(value) ? std::clamp(value, 0.0f, 0.08f) : 0.025f;
}
inline Mesh mesh(float distance, float width, bool curved) {
    Mesh verts{};
    constexpr float halfAngle = 0.30f;
    const float radius = width / (2.0f * std::sin(halfAngle));
    for (int i = 0; i <= kSegments; ++i) {
        float u = static_cast<float>(i) / kSegments;
        float angle = (u * 2.0f - 1.0f) * halfAngle;
        float x = curved ? radius * std::sin(angle) : (u - 0.5f) * width;
        float z = -distance + (curved ? radius * (1.0f - std::cos(angle)) : 0.0f);
        float halfH = width * 9.0f / 32.0f;
        for (int row = 0; row < 2; ++row) {
            int p = (i * 2 + row) * 5;
            verts[p] = x;
            verts[p+1] = row == 0 ? -halfH : halfH;
            verts[p+2] = z;
            verts[p+3] = u;
            verts[p+4] = row == 0 ? 1.0f : 0.0f;
        }
    }
    return verts;
}
inline float stickRate(float y) {
    constexpr float deadzone = 0.22f;
    if (!std::isfinite(y) || std::abs(y) <= deadzone) return 0.0f;
    return std::copysign((std::min(std::abs(y), 1.0f) - deadzone) /
                         (1.0f - deadzone) * 0.03f, y);
}
} // namespace cinema
