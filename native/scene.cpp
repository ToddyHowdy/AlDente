#include "scene.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <limits>

namespace aldente {
namespace {
constexpr std::uint32_t maxVertices = 8'000'000, maxIndices = 24'000'000;
std::uint32_t readU32(std::istream& input) {
    unsigned char b[4];
    if (!input.read(reinterpret_cast<char*>(b), 4)) throw std::runtime_error("Unexpected end of capture");
    return std::uint32_t(b[0]) | std::uint32_t(b[1]) << 8 | std::uint32_t(b[2]) << 16 | std::uint32_t(b[3]) << 24;
}
float readFloat(std::istream& input) {
    static_assert(sizeof(float) == 4);
    float f = std::bit_cast<float>(readU32(input));
    if (!std::isfinite(f)) throw std::runtime_error("Non-finite capture value");
    return f;
}
template<std::size_t N> void readArray(std::istream& input, std::array<float, N>& a) {
    for (float& f : a) f = readFloat(input);
}
}
Scene loadScene(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open capture: " + path.string());
    char magic[8];
    if (!input.read(magic, 8) || std::string_view(magic, 8) != "ALDENTE1") throw std::runtime_error("Not an Al Dente capture");
    if (readU32(input) != 1) throw std::runtime_error("Unsupported capture version");
    const auto vertexCount = readU32(input), indexCount = readU32(input), flags = readU32(input);
    if (!vertexCount || vertexCount > maxVertices || !indexCount || indexCount > maxIndices || indexCount % 3 || flags > 1)
        throw std::runtime_error("Invalid capture counts or flags");
    const std::uint64_t expected = 48ull + 44ull * vertexCount + 4ull * indexCount;
    if (std::filesystem::file_size(path) != expected) throw std::runtime_error("Capture length does not match header");
    Scene scene;
    scene.hasCamera = flags == 1;
    readArray(input, scene.cameraPosition); readArray(input, scene.cameraForward);
    scene.vertices.resize(vertexCount);
    scene.indices.resize(indexCount);
    // The disk layout is packed little-endian IEEE floats and uint32 indices.
    // Read large contiguous blocks on supported hosts, then validate every value.
    static_assert(std::is_trivially_copyable_v<Vertex> && sizeof(Vertex) == 44);
    if constexpr (std::endian::native == std::endian::little &&
                  std::numeric_limits<float>::is_iec559) {
        if (!input.read(reinterpret_cast<char*>(scene.vertices.data()),
                        std::streamsize(scene.vertices.size() * sizeof(Vertex))) ||
            !input.read(reinterpret_cast<char*>(scene.indices.data()),
                        std::streamsize(scene.indices.size() * sizeof(uint32_t))))
            throw std::runtime_error("Unexpected end of capture");
        const auto finite = [](const auto& values) {
            return std::all_of(values.begin(), values.end(), [](float v) { return std::isfinite(v); });
        };
        for (const auto& vertex : scene.vertices)
            if (!finite(vertex.position) || !finite(vertex.normal) || !finite(vertex.color) || !finite(vertex.uv))
                throw std::runtime_error("Non-finite capture value");
    } else {
        for (auto& vertex : scene.vertices) {
            readArray(input, vertex.position); readArray(input, vertex.normal);
            readArray(input, vertex.color); readArray(input, vertex.uv);
        }
        for (auto& index : scene.indices) index = readU32(input);
    }
    for (auto index : scene.indices)
        if (index >= vertexCount) throw std::runtime_error("Triangle index out of bounds");
    calculateBounds(scene);
    scene.materials = loadMaterials(path, indexCount);
    // UV1 is optional and stored separately to preserve ALDENTE1 compatibility.
    scene.lightUV.resize(vertexCount, {-1.f,-1.f});
    auto uvPath = path; uvPath += ".lightuv";
    if (std::filesystem::exists(uvPath)) {
        std::ifstream uv(uvPath, std::ios::binary);
        char signature[8];
        if (!uv.read(signature,8) || std::string_view(signature,8)!="ALDUV2V1" ||
            readU32(uv)!=vertexCount || std::filesystem::file_size(uvPath)!=12ull+8ull*vertexCount)
            throw std::runtime_error("Invalid lightmap UV sidecar");
        if constexpr (std::endian::native == std::endian::little && std::numeric_limits<float>::is_iec559) {
            if (!uv.read(reinterpret_cast<char*>(scene.lightUV.data()), std::streamsize(8ull*vertexCount)))
                throw std::runtime_error("Truncated lightmap UVs");
            for (const auto& pair: scene.lightUV) if (!std::isfinite(pair[0]) || !std::isfinite(pair[1]))
                throw std::runtime_error("Non-finite lightmap UV");
        } else for (auto& pair: scene.lightUV) readArray(uv,pair);
    }
    auto lightingPath = path; lightingPath += ".lighting";
    if (std::filesystem::exists(lightingPath)) {
        std::ifstream input(lightingPath);
        std::string signature, extra;
        if (!(input >> signature) || signature != "ALDLIGHT1") throw std::runtime_error("Invalid scene lighting header");
        for (auto* values : {&scene.lighting.direction, &scene.lighting.sun, &scene.lighting.sky,
                             &scene.lighting.equator, &scene.lighting.ground})
            for (float& value : *values) if (!(input >> value) || !std::isfinite(value))
                throw std::runtime_error("Invalid scene lighting value");
        if (input >> extra || scene.lighting.direction[3] != 1.f)
            throw std::runtime_error("Invalid scene lighting payload");
    }
    return scene;
}
void calculateBounds(Scene& scene) {
    if (scene.vertices.empty()) throw std::runtime_error("Empty scene");
    scene.minimum = scene.maximum = scene.vertices.front().position;
    for (const auto& v : scene.vertices) for (int axis = 0; axis < 3; ++axis) {
        scene.minimum[axis] = std::min(scene.minimum[axis], v.position[axis]);
        scene.maximum[axis] = std::max(scene.maximum[axis], v.position[axis]);
    }
}
Scene demoScene() {
    // Original, synthetic test geometry: a ground plane and two raised blocks.
    Scene scene;
    auto quad = [&](std::array<float,3> a, std::array<float,3> b, std::array<float,3> c, std::array<float,3> d,
                    std::array<float,3> n, std::array<float,3> color) {
        auto base = static_cast<std::uint32_t>(scene.vertices.size());
        scene.vertices.insert(scene.vertices.end(), {{a,n,color,{0,0}}, {b,n,color,{1,0}}, {c,n,color,{1,1}}, {d,n,color,{0,1}}});
        for (auto i : {0u,1u,2u,0u,2u,3u}) scene.indices.push_back(base+i);
    };
    quad({-12,0,-12},{-12,0,12},{12,0,12},{12,0,-12},{0,1,0},{.22f,.33f,.36f});
    auto block = [&](float x, float z, float h, std::array<float,3> color) {
        float a=x-2, b=x+2, c=z-2, d=z+2;
        quad({a,h,c},{a,h,d},{b,h,d},{b,h,c},{0,1,0},color);
        quad({a,0,c},{a,h,c},{b,h,c},{b,0,c},{0,0,-1},color);
        quad({b,0,d},{b,h,d},{a,h,d},{a,0,d},{0,0,1},color);
        quad({a,0,d},{a,h,d},{a,h,c},{a,0,c},{-1,0,0},color);
        quad({b,0,c},{b,h,c},{b,h,d},{b,0,d},{1,0,0},color);
    };
    block(-4,0,3,{.95f,.48f,.12f}); block(4,-3,6,{.2f,.55f,.85f});
    calculateBounds(scene);
    scene.materials = demoMaterials(static_cast<uint32_t>(scene.indices.size()));
    scene.lightUV.resize(scene.vertices.size(), {-1.f,-1.f});
    return scene;
}
void printScene(const Scene& s) {
    std::cout << "Vertices: " << s.vertices.size() << "\nTriangles: " << s.indices.size()/3 << "\nBounds: ";
    for (auto f : s.minimum) std::cout << f << ' ';
    std::cout << "to "; for (auto f : s.maximum) std::cout << f << ' ';
    std::cout << "\nTextures: " << s.materials.textures.size()-1 << "\nDraw ranges: " << s.materials.draws.size();
    size_t dataTextures = 0;
    for (const auto& texture : s.materials.textures) if (texture.linearData) ++dataTextures;
    std::cout << "\nLinear data textures: " << dataTextures;
    uint64_t terrainTriangles = 0, uvTerrainTriangles = 0, skyTriangles = 0;
    uint64_t waterTriangles = 0, waterfallTriangles = 0, bakedTriangles = 0;
    for (const auto& draw : s.materials.draws) {
        if (draw.tintCutoff[3] == -3 || draw.tintCutoff[3] == -5) terrainTriangles += draw.count / 3;
        if (draw.tintCutoff[3] == -5) uvTerrainTriangles += draw.count / 3;
        if (draw.tintCutoff[3] == -4) skyTriangles += draw.count / 3;
        if (draw.tintCutoff[3] == -6) waterTriangles += draw.count / 3;
        if (draw.tintCutoff[3] == -7) waterfallTriangles += draw.count / 3;
        if (draw.lightmap && s.lightUV.size() == s.vertices.size()) {
            for (uint32_t i = draw.first; i < draw.first+draw.count; i+=3) {
                bool valid = true;
                for (uint32_t j=0; j<3; ++j) {
                    const auto& uv=s.lightUV[s.indices[i+j]];
                    valid &= uv[0]>=0.f && uv[0]<=1.f && uv[1]>=0.f && uv[1]<=1.f;
                }
                if (valid) ++bakedTriangles;
            }
        }
    }
    std::cout << "\nTerrain triangles: " << terrainTriangles << " (UV: " << uvTerrainTriangles << "); sky triangles: " << skyTriangles;
    std::cout << "\nWater triangles: " << waterTriangles << "; waterfall triangles: " << waterfallTriangles;
    std::cout << "\nBaked lightmap triangles: " << bakedTriangles << "; captured scene lighting: " << (s.lighting.direction[3] > .5f ? "yes" : "no");
    std::cout << "\nCaptured camera: " << (s.hasCamera ? "yes" : "no") << '\n';
}
}
