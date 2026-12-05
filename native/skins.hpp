#pragma once
#include "live.hpp"
#include "scene.hpp"
#include <optional>
#include <span>
#include <vector>

namespace aldente {
constexpr uint32_t maxSkinVertices=32768, skinChunk=48;
struct SkinRange { uint32_t slot{}, first{}, count{}; };
struct SkinVertex { std::array<float,3> position, normal; };
struct SkinPose {
    SkinRange range;
    std::vector<SkinVertex> vertices;
    uint64_t revision{}; // zero means no complete pose yet
};
std::vector<SkinRange> loadSkinRanges(const std::filesystem::path&, const Scene&, const ObjectCapture&, const CaptureToken&, bool includePlayer);
// Per-mesh assembly: only a complete pose is published. Missing chunks never
// partially overwrite the previous pose, and older sequences cannot rewind it.
class SkinAssembler {
public:
    SkinAssembler(CaptureToken token, std::vector<SkinRange> ranges);
    bool ingest(std::span<const uint8_t> packet);
    const std::vector<SkinPose>& poses() const { return poses_; }
    uint64_t completed() const { return completed_; }
private:
    struct Pending {
        std::optional<uint32_t> sequence;
        std::vector<SkinVertex> vertices;
        std::vector<uint8_t> chunks;
        size_t received{};
    };
    CaptureToken token_;
    std::vector<SkinPose> poses_;
    std::vector<Pending> pending_;
    std::vector<int> slots_;
    uint64_t completed_{};
};
class SkinReceiver {
public:
    SkinReceiver(uint16_t port, CaptureToken token, std::vector<SkinRange> ranges);
    ~SkinReceiver();
    SkinReceiver(const SkinReceiver&)=delete;
    SkinReceiver& operator=(const SkinReceiver&)=delete;
    void poll();
    uint16_t localPort() const;
    const auto& poses() const { return assembler_.poses(); }
    uint64_t completed() const { return assembler_.completed(); }
    uint64_t rejected() const { return rejected_; }
private:
    SkinAssembler assembler_;
    int socket_=-1;
    uint64_t rejected_{};
};
}
