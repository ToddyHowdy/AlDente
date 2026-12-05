#include "takeover.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>

static void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
int main() {
    using namespace aldente;
    check(!canHideUnity(false,false), "no hiding without interface");
    check(!canHideUnity(false,true), "stale HUD cannot authorize hiding");
    check(!canHideUnity(true,false), "wait for HUD");
    check(canHideUnity(true,true), "interface and HUD ready");
    auto dir = std::filesystem::temp_directory_path() / ("aldente-takeover-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(dir);
    auto status = dir / "viewer.txt", lease = dir / "takeover.txt";
    check(sourceCaptureName("/tmp/a.recovered.ald") == "a.ald", "capture mapping");
    check(sourceCaptureName("/tmp/a.ald").empty(), "reject non-recovered capture");
    {
        TakeoverLease owner(status,"/tmp/track with spaces.recovered.ald");
        check(owner.available(), "session available");
        check(!owner.refresh(TakeoverMode::hide,false,0), "no lease without live frames");
        check(!std::filesystem::exists(lease), "no file before opt-in");
        check(owner.refresh(TakeoverMode::hide,true,1), "hide request");
        std::ifstream in(lease); std::string capture,mode;
        std::getline(in,capture); std::getline(in,mode); in.close();
        check(capture=="track with spaces.ald" && mode=="hide", "capture-scoped contents");
        check(owner.refresh(TakeoverMode::suppress,true,1.1), "mode change");
        std::ifstream updated(lease); std::getline(updated,capture); std::getline(updated,mode); updated.close();
        check(mode=="suppress", "atomic replacement");
        check(!owner.refresh(TakeoverMode::suppress,false,2), "release on lost live frame");
        check(!std::filesystem::exists(lease), "lease removed on disconnect");
        check(owner.refresh(TakeoverMode::hide,true,3), "new opt-in");
    }
    check(!std::filesystem::exists(lease), "RAII release on scene switch");
    TakeoverLease manual({},"/tmp/track.recovered.ald");
    check(!manual.refresh(TakeoverMode::hide,true,1), "no takeover in manual mode");
    std::filesystem::remove_all(dir);
    std::cout<<"Takeover lease tests passed\n";
}
