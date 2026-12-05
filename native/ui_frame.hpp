#pragma once
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <vector>
#include <array>
#include <utility>

namespace aldente {
// Fixed-size, bottom-up RGBA8 screen capture. Files are replaced atomically by
// the game; no texture data is accepted from a partially written frame.
inline constexpr uint32_t uiWidth=960, uiHeight=540;
struct UiFrame {
    uint64_t revision=0;
    bool keyed=false, menu=false;
    std::vector<uint8_t> pixels;
};
inline std::optional<UiFrame> readUiFrame(const std::filesystem::path& path) {
    constexpr size_t bytes=size_t(uiWidth)*uiHeight*4;
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    if (!in || in.tellg()!=std::streamoff(16+bytes)) return {};
    in.seekg(0);
    std::array<uint8_t,16> h{};
    if (!in.read(reinterpret_cast<char*>(h.data()),h.size())) return {};
    auto u32=[&](size_t i){return uint32_t(h[i])|(uint32_t(h[i+1])<<8)|(uint32_t(h[i+2])<<16)|(uint32_t(h[i+3])<<24);};
    if (h[0]!='A'||h[1]!='D'||h[2]!='U'||h[3]!='1'||u32(4)!=uiWidth||u32(8)!=uiHeight||u32(12)>2) return {};
    UiFrame frame; frame.keyed=u32(12)==1; frame.menu=u32(12)==2; frame.pixels.resize(bytes);
    if (!in.read(reinterpret_cast<char*>(frame.pixels.data()),bytes)) return {};
    return frame;
}
class UiFeed {
public:
    explicit UiFeed(std::filesystem::path path):path_(std::move(path)) {}
    void poll(double now) {
        if (path_.empty() || now<nextPoll_) return;
        nextPoll_=now+.025;
        std::error_code ec;
        auto stamp=std::filesystem::last_write_time(path_,ec);
        if(ec) { frame_.reset(); return; }
        const auto age=std::filesystem::file_time_type::clock::now()-stamp;
        if (age>std::chrono::seconds(1) || age < -std::chrono::seconds(1)) { frame_.reset(); return; }
        if (stamp_ && *stamp_==stamp && frame_) return;
        auto frame=readUiFrame(path_);
        if (!frame) return;
        stamp_=stamp; frame->revision=++revision_; frame_=std::move(frame);
    }
    const UiFrame* frame() const { return frame_?&*frame_:nullptr; }
private:
    std::filesystem::path path_;
    std::optional<std::filesystem::file_time_type> stamp_;
    std::optional<UiFrame> frame_;
    uint64_t revision_=0;
    double nextPoll_=0;
};
}
