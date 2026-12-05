#include "visibility.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace aldente {
std::vector<Bounds> drawBounds(const Scene& scene) {
    std::vector<Bounds> result;
    result.reserve(scene.materials.draws.size());
    for (const auto& draw : scene.materials.draws) {
        Bounds bounds;
        bounds.minimum.fill(std::numeric_limits<float>::infinity());
        bounds.maximum.fill(-std::numeric_limits<float>::infinity());
        for (uint32_t i = draw.first; i < draw.first + draw.count; ++i) {
            const auto& p = scene.vertices[scene.indices[i]].position;
            for (int axis = 0; axis < 3; ++axis) {
                bounds.minimum[axis] = std::min(bounds.minimum[axis], p[axis]);
                bounds.maximum[axis] = std::max(bounds.maximum[axis], p[axis]);
            }
        }
        result.push_back(bounds);
    }
    return result;
}

// Exact enclosing AABB for an affine transform (including scale/shear).
Bounds transformBounds(const Bounds& bounds,const std::array<float,16>& m) {
    Bounds result;
    for(int r=0;r<3;++r) {
        float low=m[12+r],high=low;
        for(int c=0;c<3;++c) {
            const float a=m[c*4+r]*bounds.minimum[c], b=m[c*4+r]*bounds.maximum[c];
            low+=std::min(a,b); high+=std::max(a,b);
        }
        result.minimum[r]=low; result.maximum[r]=high;
    }
    return result;
}

Frustum::Frustum(const float* m) {
    for (int i = 0; i < 4; ++i) {
        const float x = m[i*4], y = m[i*4+1], z = m[i*4+2], w = m[i*4+3];
        planes_[0][i] = w+x; // left
        planes_[1][i] = w-x; // right
        planes_[2][i] = w+y; // bottom/top (Y flip does not change the pair)
        planes_[3][i] = w-y;
        planes_[4][i] = z;   // Vulkan near plane: z >= 0
        planes_[5][i] = w-z;
    }
}

bool Frustum::intersects(const Bounds& bounds) const {
    for (const auto& p : planes_) {
        // If even the most positive corner is outside, the whole box is outside.
        // Use a scale-aware tolerance to avoid clipping on numerical boundaries.
        double distance = p[3], magnitude = std::abs(double(p[3]));
        for (int axis = 0; axis < 3; ++axis) {
            const double term = double(p[axis]) * (p[axis] >= 0 ? bounds.maximum[axis] : bounds.minimum[axis]);
            distance += term;
            magnitude += std::abs(term);
        }
        if (distance < -1e-5 * std::max(1.0, magnitude)) return false;
    }
    return true;
}
}
