#pragma once
#include "scene.hpp"
#include <array>
#include <vector>

namespace aldente {
struct Bounds {
    std::array<float, 3> minimum{}, maximum{};
};
// One world-space AABB per existing draw; no geometry or order is changed.
std::vector<Bounds> drawBounds(const Scene& scene);
Bounds transformBounds(const Bounds& bounds, const std::array<float,16>& matrix);

class Frustum {
public:
    // Column-major Vulkan view-projection matrix (clip Z is 0..W).
    explicit Frustum(const float* matrix);
    bool intersects(const Bounds& bounds) const;
private:
    std::array<std::array<float, 4>, 6> planes_{};
};
}
