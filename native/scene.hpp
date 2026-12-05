#pragma once
#include <array>
#include "materials.hpp"
#include <cstdint>
#include <filesystem>
#include <vector>

namespace aldente {
struct Vertex {
    std::array<float, 3> position, normal, color;
    std::array<float, 2> uv;
};
static_assert(sizeof(Vertex) == 44);
// Five std140 vec4s; w of direction marks captured lighting as available.
struct SceneLighting {
    std::array<float,4> direction{0,1,0,0}, sun{}, sky{}, equator{}, ground{};
};
static_assert(sizeof(SceneLighting) == 80);
struct Scene {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::array<float, 3> minimum{}, maximum{}, cameraPosition{}, cameraForward{};
    bool hasCamera = false;
    Materials materials;
    std::vector<std::array<float,2>> lightUV;
    SceneLighting lighting;
};
Scene loadScene(const std::filesystem::path& path);
Scene demoScene();
void calculateBounds(Scene& scene);
void printScene(const Scene& scene);
}
