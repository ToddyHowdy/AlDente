#include "scene.hpp"
#include <iostream>
#include <string_view>
int main(int argc, char** argv) {
    try {
        if (argc != 2) { std::cerr << "Usage: aldente-inspect <capture.ald|--demo>\n"; return 2; }
        auto scene = std::string_view(argv[1]) == "--demo" ? aldente::demoScene() : aldente::loadScene(argv[1]);
        aldente::printScene(scene);
        return 0;
    } catch (const std::exception& e) { std::cerr << "Al Dente: " << e.what() << '\n'; return 1; }
}
