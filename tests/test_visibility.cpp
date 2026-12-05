#include "visibility.hpp"
#include <iostream>
#include <stdexcept>

using namespace aldente;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
int main() {
    const float identity[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    Frustum f(identity);
    require(f.intersects({{-.5f,-.5f,.2f},{.5f,.5f,.8f}}), "Inside");
    require(!f.intersects({{1.1f,0,0},{2,1,1}}), "Right");
    require(!f.intersects({{-2,0,0},{-1.1f,1,1}}), "Left");
    require(!f.intersects({{0,1.1f,0},{1,2,1}}), "Top");
    require(!f.intersects({{0,-2,0},{1,-1.1f,1}}), "Bottom");
    require(!f.intersects({{0,0,-1},{1,1,-.1f}}), "Vulkan near");
    require(!f.intersects({{0,0,1.1f},{1,1,2}}), "Far");
    require(f.intersects({{-2,-2,-2},{2,2,2}}), "Enclosing camera");
    require(f.intersects({{1,0,0},{2,1,1}}), "Touching plane");
    const float translated[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, -10,0,0,1};
    require(Frustum(translated).intersects({{9,0,0},{11,1,1}}), "Translated matrix");
    auto scene=demoScene(); auto bounds=drawBounds(scene);
    require(bounds.size()==scene.materials.draws.size(), "Draw count");
    require(bounds[0].minimum==std::array<float,3>{-12,0,-12}, "Ground minimum");
    require(bounds[0].maximum==std::array<float,3>{12,0,12}, "Ground maximum");
    std::cout << "13 visibility checks passed\n";
}
