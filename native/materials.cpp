#include "materials.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>

namespace aldente {
namespace {
uint32_t readU32(std::istream& stream) {
    unsigned char b[4];
    if (!stream.read(reinterpret_cast<char*>(b), 4)) throw std::runtime_error("Truncated RGBA header");
    return uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24;
}
TexturePixels readTexture(const std::filesystem::path& path, uint64_t remainingBytes) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Missing texture: " + path.string());
    TexturePixels image;
    image.width = readU32(input); image.height = readU32(input);
    uint64_t bytes = uint64_t(image.width) * image.height * 4;
    if (!image.width || !image.height || image.width > 8192 || image.height > 8192 || bytes > remainingBytes ||
        std::filesystem::file_size(path) != bytes + 8)
        throw std::runtime_error("Invalid texture dimensions, budget or file size: " + path.string());
    image.rgba.resize(static_cast<size_t>(bytes));
    if (!input.read(reinterpret_cast<char*>(image.rgba.data()), static_cast<std::streamsize>(bytes)))
        throw std::runtime_error("Truncated RGBA pixels");
    return image;
}
void addFallback(Materials& result, uint32_t first, uint32_t count) {
    if (count) result.draws.push_back(DrawRange{first, count, 0});
}
}
Materials loadMaterials(const std::filesystem::path& capture, uint32_t indexCount) {
    Materials result;
    auto sidecar = capture; sidecar += ".draws";
    if (!std::filesystem::exists(sidecar)) {
        addFallback(result, 0, indexCount);
        return result;
    }
    std::ifstream input(sidecar);
    std::string magic, folder, line;
    if (!std::getline(input, magic) || (magic != "ALDMAT1" && magic != "ALDMAT2" && magic != "ALDMAT3") || !std::getline(input, folder) || folder.empty())
        throw std::runtime_error("Invalid material sidecar header");
    auto textureDir = capture.parent_path() / std::filesystem::path(folder);
    // Data and color images use distinct Vulkan formats, even for the same file.
    std::map<std::pair<uint32_t, bool>, uint32_t> ids{{{0, false}, 0}, {{0, true}, 0}};
    uint32_t previous = 0;
    uint64_t budget = 1024ull * 1024 * 1024; // bounded CPU/GPU texture payload
    while (std::getline(input, line)) {
        if (line.empty()) continue;
        DrawRange draw;
        std::istringstream row(line);
        if (!(row >> draw.first >> draw.count >> draw.texture
              >> draw.uv[0] >> draw.uv[1] >> draw.uv[2] >> draw.uv[3]
              >> draw.tintCutoff[0] >> draw.tintCutoff[1] >> draw.tintCutoff[2] >> draw.tintCutoff[3]))
            throw std::runtime_error("Malformed material draw range");
        if (magic != "ALDMAT1" && !(row >> draw.green >> draw.blue
            >> draw.greenUV[0] >> draw.greenUV[1] >> draw.greenUV[2] >> draw.greenUV[3]
            >> draw.blueUV[0] >> draw.blueUV[1] >> draw.blueUV[2] >> draw.blueUV[3]))
            throw std::runtime_error("Malformed extended material draw range");
        if (magic == "ALDMAT3" && !(row >> draw.lightmap))
            throw std::runtime_error("Missing lightmap ID");
        std::string extra;
        if (row >> extra || draw.first < previous || !draw.count || draw.first % 3 || draw.count % 3 ||
            uint64_t(draw.first) + draw.count > indexCount || draw.texture > 100000 ||
            !std::all_of(draw.uv.begin(), draw.uv.end(), [](float v){return std::isfinite(v);}) ||
            !std::all_of(draw.tintCutoff.begin(), draw.tintCutoff.end(), [](float v){return std::isfinite(v);}) ||
            draw.green > 100000 || draw.blue > 100000 || draw.lightmap > 100000 ||
            !std::all_of(draw.greenUV.begin(), draw.greenUV.end(), [](float v){return std::isfinite(v);}) ||
            !std::all_of(draw.blueUV.begin(), draw.blueUV.end(), [](float v){return std::isfinite(v);}) ||
            (!(draw.tintCutoff[3] >= -1 && draw.tintCutoff[3] <= 1) &&
             !(magic != "ALDMAT1" && (draw.tintCutoff[3] == -3 || draw.tintCutoff[3] == -4 || draw.tintCutoff[3] == -5 ||
                draw.tintCutoff[3] == -6 || draw.tintCutoff[3] == -7))) ||
            ((draw.tintCutoff[3] == -3 || draw.tintCutoff[3] == -5 || draw.tintCutoff[3] == -6) && (!draw.texture || !draw.green || !draw.blue)) ||
            (draw.tintCutoff[3] == -7 && !draw.texture))
            throw std::runtime_error("Invalid material draw range");
        // Resolve IDs into a deduplicated table keyed by texture and color space.
        const float mode = draw.tintCutoff[3];
        for (auto* id : {&draw.texture, &draw.green, &draw.blue, &draw.lightmap}) {
            bool linear = id == &draw.lightmap || (mode == -6 && id != &draw.texture) || (mode == -7 && id == &draw.texture);
            const auto key = std::make_pair(*id, linear);
            if (!ids.contains(key)) {
                uint32_t internal = 0;
                try {
                    auto pixels = readTexture(textureDir / (std::to_string(*id) + ".rgba"), budget);
                    if (id == &draw.lightmap && pixels.rgba[3] != 128)
                        throw std::runtime_error("Invalid baked lightmap encoding");
                    pixels.linearData = linear;
                    budget -= pixels.rgba.size();
                    internal = static_cast<uint32_t>(result.textures.size());
                    result.textures.push_back(std::move(pixels));
                } catch (const std::exception& e) { std::cerr << "Texture fallback: " << e.what() << '\n'; }
                ids.emplace(key, internal);
            }
            *id = ids.at(key);
        }
        if ((draw.tintCutoff[3] == -3 || draw.tintCutoff[3] == -5) && (!draw.texture || !draw.green || !draw.blue)) {
            std::cerr << "Incomplete terrain draw; using preview color\n";
            draw.texture = draw.green = draw.blue = 0;
            draw.tintCutoff = {0.65f, 0.72f, 0.8f, -1};
        }
        if ((mode == -6 && (!draw.texture || !draw.green || !draw.blue)) || (mode == -7 && !draw.texture)) {
            std::cerr << "Incomplete water draw; using preview color\n";
            draw.texture = draw.green = draw.blue = 0;
            draw.tintCutoff = {0.05f, 0.35f, 0.42f, -1};
        }
        addFallback(result, previous, draw.first - previous);
        result.draws.push_back(draw);
        previous = draw.first + draw.count;
    }
    addFallback(result, previous, indexCount - previous);
    return result;
}
Materials demoMaterials(uint32_t indexCount) {
    Materials result;
    TexturePixels checker;
    checker.width = checker.height = 8; checker.rgba.resize(8*8*4);
    for (unsigned y=0; y<8; ++y) for (unsigned x=0; x<8; ++x) {
        size_t p=(y*8+x)*4;
        checker.rgba[p]=checker.rgba[p+1]=checker.rgba[p+2]=((x+y)%2)?180:60;
        checker.rgba[p+3]=255;
    }
    result.textures.push_back(std::move(checker));
    DrawRange ground{0,6,1}; ground.uv={4,4,0,0}; ground.tintCutoff={1,1,1,-1};
    result.draws.push_back(ground);
    addFallback(result,6,indexCount-6);
    return result;
}
}
