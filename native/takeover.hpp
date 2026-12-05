#pragma once
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace aldente {
// A short lease, owned by the viewer, not the launcher. Merely keeping the
// launcher alive must never leave the original game hidden after a crash.
enum class TakeoverMode { normal, suppress, hide };
// A hide request is allowed only after the interface is producing a HUD.
inline bool canHideUnity(bool interfaceEnabled, bool keyedHud) {
    return interfaceEnabled && keyedHud;
}
inline const char* takeoverName(TakeoverMode mode) {
    switch (mode) {
        case TakeoverMode::suppress: return "suppress";
        case TakeoverMode::hide: return "hide";
        default: return "normal";
    }
}
inline std::string sourceCaptureName(const std::filesystem::path& path) {
    auto name = path.filename().string();
    const std::string suffix = ".recovered.ald";
    if (!name.ends_with(suffix)) return {};
    name.resize(name.size() - suffix.size());
    return name.empty() ? std::string{} : name + ".ald";
}
class TakeoverLease {
public:
    TakeoverLease(const std::filesystem::path& status, const std::filesystem::path& capture)
        : path_(status.empty() ? std::filesystem::path{} : status.parent_path() / "takeover.txt"),
          capture_(sourceCaptureName(capture)) {}
    ~TakeoverLease() { release(); }
    TakeoverLease(const TakeoverLease&) = delete;
    TakeoverLease& operator=(const TakeoverLease&) = delete;
    bool available() const { return !path_.empty() && !capture_.empty(); }
    // Called only after a successfully submitted live frame. No frame, no lease.
    bool refresh(TakeoverMode mode, bool liveFrame, double now) {
        if (!available() || mode == TakeoverMode::normal || !liveFrame) {
            release(); return false;
        }
        if (active_ && mode == mode_ && now < nextWrite_) return true;
        auto temporary = path_; temporary += ".tmp";
        {
            std::ofstream out(temporary, std::ios::trunc);
            out << capture_ << '\n' << takeoverName(mode) << '\n';
            out.close();
            if (!out) { release(); return false; }
        }
        // POSIX atomic replacement; keep platform-specific operations here for
        // the eventual Windows port (which will need replace-existing semantics).
        std::error_code error;
        std::filesystem::rename(temporary, path_, error);
        if (error) {
            std::filesystem::remove(temporary, error);
            release(); return false;
        }
        active_ = true; mode_ = mode; nextWrite_ = now + .25;
        return true;
    }
    void release() noexcept {
        if (active_) {
            std::error_code error;
            std::filesystem::remove(path_, error);
        }
        active_ = false;
        mode_ = TakeoverMode::normal;
        nextWrite_ = 0;
    }
private:
    std::filesystem::path path_;
    std::string capture_;
    bool active_ = false;
    double nextWrite_ = 0;
    TakeoverMode mode_ = TakeoverMode::normal;
};
}
