#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace aldente {
struct TexturePixels {
    uint32_t width = 1, height = 1;
    std::vector<uint8_t> rgba{255, 255, 255, 255};
    bool linearData = false; // Noise/normal maps must not receive sRGB decoding.
};
struct DrawRange {
    uint32_t first = 0, count = 0, texture = 0;
    std::array<float, 4> uv{1, 1, 0, 0};
    // -7 waterfall, -6 water, -5 UV terrain, -4 sky, -3 triplanar terrain,
    // -2 legacy vertex color, -1 opaque, >=0 alpha cutoff.
    std::array<float, 4> tintCutoff{1, 1, 1, -2};
    uint32_t green = 0, blue = 0;
    std::array<float, 4> greenUV{1, 1, 0, 0}, blueUV{1, 1, 0, 0};
    uint32_t lightmap = 0;
};
struct Materials {
    std::vector<TexturePixels> textures{TexturePixels{}};
    std::vector<DrawRange> draws;
};
Materials loadMaterials(const std::filesystem::path& capture, uint32_t indexCount);
Materials demoMaterials(uint32_t indexCount);
}
