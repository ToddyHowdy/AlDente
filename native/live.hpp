#pragma once
#include "materials.hpp"
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace aldente {
using CaptureToken = std::array<uint8_t,16>;
struct Pose {
    std::array<float,3> position{}, forward{}, up{};
};
struct LiveFrame {
    uint32_t sequence{};
    Pose camera, player;
    float fov{}, nearPlane{}, farPlane{};
    bool hasPlayer{};
};
struct LiveCapture {
    CaptureToken token{};
    std::optional<Pose> player;
    // Index intervals in the original capture, preserved by offline recovery.
    std::vector<std::pair<uint32_t,uint32_t>> playerRanges;
};
constexpr size_t livePacketSize = 116;
LiveCapture loadLiveCapture(const std::filesystem::path& capture, uint32_t indexCount);
std::optional<LiveFrame> decodeLiveFrame(std::span<const uint8_t> bytes, const CaptureToken& token);
// Split only at player interval boundaries. Material state and triangle order
// are preserved, including fallback ranges in older material sidecars.
std::vector<bool> classifyPlayerDraws(std::vector<DrawRange>& draws, const LiveCapture& capture);

// Slot 0 is immutable world geometry. Other slots contain world-space
// deltas from the original capture, not local or absolute poses.
using ObjectMatrix = std::array<float,16>;
inline constexpr ObjectMatrix identityMatrix{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
inline constexpr uint32_t maxLiveObjects = 4096;
inline constexpr size_t objectRecordSize = 72, maxObjectPacketSize = 32 + 16 * objectRecordSize;
struct ObjectState {
    ObjectMatrix matrix = identityMatrix;
    bool visible = true;
    bool operator==(const ObjectState&) const = default;
};
struct ObjectRange {
    uint32_t slot{}, first{}, count{};
    bool player{};
};
struct ObjectCapture {
    std::vector<ObjectRange> ranges;
};
struct ObjectUpdate { uint32_t slot{}; ObjectState state; };
struct ObjectPacket { uint32_t sequence{}; std::vector<ObjectUpdate> updates; };
std::optional<ObjectCapture> loadObjectCapture(const std::filesystem::path& capture,
    uint32_t indexCount, const CaptureToken& token);
std::vector<uint32_t> classifyObjectDraws(std::vector<DrawRange>& draws,
    const ObjectCapture& capture, bool includePlayer = true);
std::optional<ObjectPacket> decodeObjectPacket(std::span<const uint8_t> bytes,
    const CaptureToken& token, uint32_t slotCount);

class LiveReceiver {
public:
    using Clock = std::chrono::steady_clock;
    LiveReceiver(uint16_t port, CaptureToken token, uint32_t objectCount=0);
    ~LiveReceiver();
    LiveReceiver(const LiveReceiver&) = delete;
    LiveReceiver& operator=(const LiveReceiver&) = delete;
    void poll();
    uint16_t localPort() const;
    const std::optional<LiveFrame>& latest() const { return latest_; }
    double ageMs() const;
    bool connected() const { return latest_.has_value() && ageMs() < 1000.; }
    uint64_t accepted() const { return accepted_; }
    uint64_t gaps() const { return gaps_; }
    uint64_t rejected() const { return rejected_; }
    const std::vector<ObjectState>& objects() const { return objects_; }
    uint64_t objectUpdates() const { return objectUpdates_; }
    uint64_t objectRejected() const { return objectRejected_; }
    uint32_t seenObjects() const { return seenObjects_; }
private:
    int socket_ = -1;
    CaptureToken token_;
    std::optional<LiveFrame> latest_;
    Clock::time_point received_{};
    uint64_t accepted_ = 0, gaps_ = 0, rejected_ = 0;
    std::vector<ObjectState> objects_;
    std::vector<std::optional<uint32_t>> objectSequences_;
    uint64_t objectUpdates_ = 0, objectRejected_ = 0;
    uint32_t seenObjects_ = 0;
    // V2 frames are published only once the camera and every slot are present.
    std::optional<uint32_t> pendingSequence_;
    std::optional<LiveFrame> pendingCamera_;
    std::vector<ObjectState> pendingObjects_;
    std::vector<uint8_t> pendingSeen_;
    uint32_t pendingCount_ = 0;
    bool beginSnapshot(uint32_t sequence);
    void publishCamera(const LiveFrame& frame);
    void publishSnapshot();
};
}
