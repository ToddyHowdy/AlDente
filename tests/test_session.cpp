#include "session.hpp"
#include <cassert>
#include <chrono>
#include <iostream>
int main() {
    const auto path=std::filesystem::temp_directory_path()/
        ("aldente-session-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    assert(!aldente::readSessionStatus(path).ready());
    { std::ofstream out(path); out<<"ready\n/path with spaces/race.ald\n"; }
    auto ready=aldente::readSessionStatus(path);
    assert(ready.ready() && ready.detail=="/path with spaces/race.ald");
    { std::ofstream out(path); out<<"loading\r\nnew race\r\n"; }
    auto loading=aldente::readSessionStatus(path);
    assert(!loading.ready() && loading.detail=="new race" && loading!=ready);
    { std::ofstream out(path); out<<"ready\n"; }
    assert(!aldente::readSessionStatus(path).ready());
    std::filesystem::remove(path);
    std::cout<<"Session status tests passed\n";
}
