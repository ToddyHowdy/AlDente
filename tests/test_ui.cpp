#include "ui_frame.hpp"
#include <iostream>
#include <stdexcept>

static void check(bool result,const char* message) {
    if(!result) throw std::runtime_error(message);
}
static void writeFrame(const std::filesystem::path& path, uint32_t mode, bool truncated=false) {
    std::ofstream out(path,std::ios::binary|std::ios::trunc);
    out.write("ADU1",4);
    auto u32=[&](uint32_t x){for(unsigned i=0;i<4;++i) out.put(char(x>>(i*8)));};
    u32(aldente::uiWidth); u32(aldente::uiHeight); u32(mode);
    std::vector<char> pixels(truncated?10:aldente::uiWidth*aldente::uiHeight*4,42);
    out.write(pixels.data(),pixels.size());
}
int main() {
    using namespace aldente;
    auto dir=std::filesystem::temp_directory_path()/("aldente-ui-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(dir);
    auto file=dir/"ui.rgba";
    check(!readUiFrame(file),"missing file");
    writeFrame(file,1,true); check(!readUiFrame(file),"reject truncated frame");
    writeFrame(file,9); check(!readUiFrame(file),"reject invalid mode");
    writeFrame(file,1);
    auto frame=readUiFrame(file); check(frame && frame->keyed && !frame->menu,"HUD mode");
    check(frame->pixels.size()==uiWidth*uiHeight*4 && frame->pixels[0]==42,"RGBA payload");
    UiFeed feed(file); feed.poll(0); check(feed.frame() && feed.frame()->revision==1,"first feed frame");
    feed.poll(.1); check(feed.frame()->revision==1,"no duplicate upload");
    writeFrame(file,2);
    std::filesystem::last_write_time(file,std::filesystem::file_time_type::clock::now()+std::chrono::milliseconds(20));
    feed.poll(.2); check(feed.frame() && feed.frame()->menu && !feed.frame()->keyed && feed.frame()->revision==2,"menu mode update");
    std::filesystem::last_write_time(file,std::filesystem::file_time_type::clock::now()-std::chrono::seconds(2));
    feed.poll(.3); check(!feed.frame(),"stale frame removed");
    writeFrame(file,0); feed.poll(.4); check(feed.frame() && !feed.frame()->menu && !feed.frame()->keyed,"full screen mode");
    std::filesystem::remove(file); feed.poll(.5); check(!feed.frame(),"disconnect clears frame");
    std::filesystem::remove_all(dir);
    std::cout<<"UI transport tests passed\n";
}
