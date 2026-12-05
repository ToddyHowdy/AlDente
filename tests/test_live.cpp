#include "live.hpp"
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
using namespace aldente;
namespace {
void require(bool ok,const char* why) { if(!ok) throw std::runtime_error(why); }
void u32(std::vector<uint8_t>& b,uint32_t v) { for(int i=0;i<4;++i) b.push_back(uint8_t(v>>(i*8))); }
void f32(std::vector<uint8_t>& b,float v) { u32(b,std::bit_cast<uint32_t>(v)); }
std::vector<uint8_t> packet(const CaptureToken& token,uint32_t seq,float fov=65) {
    std::vector<uint8_t> b{'A','L','D','L','I','V','E','1'};
    b.insert(b.end(),token.begin(),token.end()); u32(b,seq); u32(b,1);
    for(float f:{1.f,2.f,3.f,0.f,0.f,-1.f,0.f,1.f,0.f,fov,.1f,1000.f,
                 4.f,5.f,6.f,0.f,0.f,-1.f,0.f,1.f,0.f}) f32(b,f);
    return b;
}
}
int main() {
    try {
        CaptureToken token{}; token[0]=42;
        auto bytes=packet(token,7);
        require(bytes.size()==livePacketSize,"packet length");
        auto frame=decodeLiveFrame(bytes,token);
        require(frame && frame->sequence==7 && frame->hasPlayer && frame->camera.position[2]==3 && frame->player.position[0]==4 && frame->fov==65,"decode");
        auto wrong=token; wrong[0]++;
        require(!decodeLiveFrame(bytes,wrong),"token check");
        require(!decodeLiveFrame(std::span(bytes).first(115),token),"short packet");
        auto over=bytes; over.push_back(0); require(!decodeLiveFrame(over,token),"long packet");
        require(!decodeLiveFrame(packet(token,8,180),token),"fov check");
        require(!decodeLiveFrame(packet(token,8,std::numeric_limits<float>::quiet_NaN()),token),"nan check");
        auto bad=bytes; bad[28]=2; require(!decodeLiveFrame(bad,token),"flags check");
        auto tmp=std::filesystem::temp_directory_path()/ ("aldente-live-test-"+std::to_string(getpid())+".ald");
        auto sidecar=tmp; sidecar+=".live";
        struct Cleanup { std::filesystem::path path; ~Cleanup(){std::error_code e; std::filesystem::remove(path,e);} } cleanup{sidecar};
        { std::ofstream out(sidecar); out<<"ALDLIVE1\n2a000000000000000000000000000000\n1\n1 2 3 0 0 -1 0 1 0\n2\n3 6\n12 3\n"; }
        auto capture=loadLiveCapture(tmp,24);
        require(capture.token==token && capture.player && capture.playerRanges.size()==2,"metadata");
        std::vector<DrawRange> draws{{0,24,7}};
        auto moving=classifyPlayerDraws(draws,capture);
        require(moving==std::vector<bool>({false,true,false,true,false}),"draw classification");
        require(draws.size()==5 && draws[1].first==3 && draws[1].count==6 && draws[4].first==15 && draws[4].count==9 && draws[4].texture==7,"range preservation");
        bool invalid=false; try {loadLiveCapture(tmp,12);} catch(const std::runtime_error&) {invalid=true;}
        require(invalid,"out-of-bounds metadata");
        // Real loopback datagrams; use an ephemeral port to avoid collisions.
        LiveReceiver receiver(0,token);
        int sender=socket(AF_INET,SOCK_DGRAM,0); require(sender>=0,"test sender");
        struct Close {int fd; ~Close(){close(fd);} } closeSender{sender};
        sockaddr_in to{}; to.sin_family=AF_INET; to.sin_port=htons(receiver.localPort()); to.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        auto send=[&](const std::vector<uint8_t>& p){require(sendto(sender,p.data(),p.size(),0,reinterpret_cast<sockaddr*>(&to),sizeof(to))==static_cast<ssize_t>(p.size()),"test send");};
        require(!receiver.connected(),"initial waiting");
        send(packet(wrong,1)); send(packet(token,10)); send(packet(token,12)); send(packet(token,11)); send(packet(token,12));
        receiver.poll();
        require(receiver.connected() && receiver.latest()->sequence==12 && receiver.accepted()==2 && receiver.gaps()==1 && receiver.rejected()==3,"UDP latest/gaps/rejection");
        require(receiver.ageMs()>=0 && receiver.ageMs()<1000,"arrival age");
        std::this_thread::sleep_for(std::chrono::milliseconds(1050));
        require(!receiver.connected() && receiver.latest()->sequence==12,"stale pose held");
        send(packet(token,13)); receiver.poll();
        require(receiver.connected() && receiver.latest()->sequence==13,"resume after stale stream");
        std::cout<<"Live protocol, range splitting and real UDP loopback passed\n";
        return 0;
    } catch(const std::exception& e){std::cerr<<e.what()<<'\n'; return 1;}
}
