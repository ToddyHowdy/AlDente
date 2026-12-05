#pragma once
#include <filesystem>
#include <fstream>
#include <string>

namespace aldente {
// The supervisor atomically replaces a two-line status file. Only a ready
// record names a capture; loading/error records invalidate the old scene.
struct SessionStatus {
    std::string kind, detail;
    bool ready() const { return kind == "ready" && !detail.empty(); }
    bool operator==(const SessionStatus&) const = default;
};
inline SessionStatus readSessionStatus(const std::filesystem::path& path) {
    std::ifstream input(path);
    SessionStatus result;
    if (!std::getline(input, result.kind) || !std::getline(input, result.detail))
        return {"waiting", "Waiting for game"};
    if (!result.kind.empty() && result.kind.back() == '\r') result.kind.pop_back();
    if (!result.detail.empty() && result.detail.back() == '\r') result.detail.pop_back();
    if (result.kind != "ready" && result.kind != "loading" && result.kind != "error" && result.kind != "waiting")
        return {"error", "Invalid session status"};
    return result;
}
}
