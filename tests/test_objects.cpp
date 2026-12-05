#include "live.hpp"
#include "visibility.hpp"
#include <bit>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
using namespace aldente;
namespace {
void require(bool ok,const char* why) { if(!ok) throw std::runtime_error(why); }
void u32(std::vector<uint8_t>& b,uint32_t v) { for(int i=0;i<4;++i) b.push_back(uint8_t(v>>(i*8))); }
std::vector<uint8_t> packet(const CaptureToken& token,uint32_t sequence,std::vector<ObjectUpdate> updates,bool snapshot=false) {
    std::vector<uint8_t> b{'A','L','D','O','B','J','0','1'};
    if(snapshot) b[7]='2';
    b.insert(b.end(),token.begin(),token.end()); u32(b,sequence); u32(b,updates.size());
    for(auto& u:updates) {
        u32(b,u.slot); u32(b,u.state.visible?1:0);
        for(float f:u.state.matrix) u32(b,std::bit_cast<uint32_t>(f));
    }
    return b;
}
std::vector<uint8_t> cameraPacket(const CaptureToken& token,uint32_t sequence) {
    std::vector<uint8_t> b{'A','L','D','L','I','V','E','2'};
    b.insert(b.end(),token.begin(),token.end()); u32(b,sequence); u32(b,1);
    for(float f:{1.f,2.f,3.f,0.f,0.f,-1.f,0.f,1.f,0.f,65.f,.1f,1000.f,
                 4.f,5.f,6.f,0.f,0.f,-1.f,0.f,1.f,0.f}) u32(b,std::bit_cast<uint32_t>(f));
    return b;
}
}
int main() {
    try {
        CaptureToken token{}; token[0]=42;
        ObjectUpdate a{1,{}}, b{2,{}};
        a.state.matrix[12]=10; a.state.matrix[14]=-20; b.state.visible=false;
        auto bytes=packet(token,7,{a,b});
        auto decoded=decodeObjectPacket(bytes,token,2);
        require(decoded && decoded->sequence==7 && decoded->updates.size()==2 && decoded->updates[0].state==a.state && decoded->updates[1].state==b.state,"decode objects");
        require(!decodeObjectPacket(bytes,token,1),"slot bounds");
        require(!decodeObjectPacket(std::span(bytes).first(bytes.size()-1),token,2),"short packet");
        auto wrong=token; wrong[0]++;
        require(!decodeObjectPacket(bytes,wrong,2),"token check");
        require(!decodeObjectPacket(packet(token,8,{a,a}),token,2),"duplicate slot");
        auto invalid=a; invalid.state.matrix[0]=std::numeric_limits<float>::quiet_NaN();
        require(!decodeObjectPacket(packet(token,8,{invalid}),token,2),"nan matrix");
        invalid=a; invalid.state.matrix[0]=0;
        require(!decodeObjectPacket(packet(token,8,{invalid}),token,2),"singular matrix");
        invalid=a; invalid.state.matrix[3]=1;
        require(!decodeObjectPacket(packet(token,8,{invalid}),token,2),"projective matrix");
        auto file=std::filesystem::temp_directory_path()/ ("aldente-objects-test-"+std::to_string(getpid())+".ald");
        auto sidecar=file; sidecar+=".objects";
        struct Cleanup { std::filesystem::path path; ~Cleanup(){std::error_code e; std::filesystem::remove(path,e);} } cleanup{sidecar};
        require(!loadObjectCapture(file,30,token),"legacy fallback");
        {std::ofstream out(sidecar); out<<"ALDOBJ01\n2a000000000000000000000000000000\n3\n1 -10 12 6 1\n2 -20 3 6 0\n3 -30 0 0 0\n";}
        auto capture=loadObjectCapture(file,30,token);
        require(capture && capture->ranges.size()==3,"object metadata");
        std::vector<DrawRange> draws{{0,30,7}};
        auto slots=classifyObjectDraws(draws,*capture);
        require(slots==std::vector<uint32_t>({0,2,0,1,0}),"independent ranges");
        require(draws[1].first==3 && draws[3].first==12 && draws[4].count==12 && draws[3].texture==7,"material preservation");
        draws={{0,30,7}};
        slots=classifyObjectDraws(draws,*capture,false);
        require(slots==std::vector<uint32_t>({0,2,0}),"player toggle");
        {std::ofstream out(sidecar); out<<"ALDOBJ01\n2a000000000000000000000000000000\n2\n1 -10 3 6 1\n2 -20 6 3 0\n";}
        bool overlap=false; try{loadObjectCapture(file,30,token);}catch(const std::runtime_error&){overlap=true;}
        require(overlap,"overlap rejection");
        Bounds original{{-1,-2,-3},{2,4,6}};
        auto transform=identityMatrix; transform[0]=0; transform[1]=2; transform[4]=-1; transform[5]=0; transform[12]=10; transform[14]=20;
        auto moved=transformBounds(original,transform);
        require(moved.minimum==std::array<float,3>{6,-2,17} && moved.maximum==std::array<float,3>{12,4,26},"rotated and scaled bounds");
        LiveReceiver receiver(0,token,2);
        int sender=socket(AF_INET,SOCK_DGRAM,0); require(sender>=0,"test socket");
        struct Close {int fd; ~Close(){close(fd);} } closeSender{sender};
        sockaddr_in to{}; to.sin_family=AF_INET; to.sin_port=htons(receiver.localPort()); to.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        auto send=[&](const std::vector<uint8_t>& p){require(sendto(sender,p.data(),p.size(),0,reinterpret_cast<sockaddr*>(&to),sizeof(to))==static_cast<ssize_t>(p.size()),"test send");};
        send(packet(token,10,{a})); send(packet(token,10,{b}));
        auto updated=a; updated.state.matrix[12]=30;
        send(packet(token,12,{updated})); send(packet(token,11,{a})); send(packet(wrong,13,{b}));
        receiver.poll();
        require(receiver.seenObjects()==2 && receiver.objectUpdates()==3 && receiver.objectRejected()==1,"per-object UDP sequence tracking");
        require(receiver.objects()[1]==updated.state && !receiver.objects()[2].visible,"independent live state");
        require(receiver.objects()[0].matrix==identityMatrix && receiver.objects()[0].visible,"static slot untouched");
        require(receiver.accepted()==0 && receiver.rejected()==0,"camera statistics independent");
        // V2 publishes all poses and the camera as one frame. Poll between
        // fragments deliberately, reproducing a viewer faster than the game.
        send(cameraPacket(token,20)); receiver.poll();
        require(!receiver.latest() && receiver.objects()[1]==updated.state,"camera cannot publish without objects");
        send(packet(token,20,{a},true)); receiver.poll();
        require(!receiver.latest() && receiver.objects()[1]==updated.state,"partial objects cannot publish");
        send(packet(token,20,{b},true)); receiver.poll();
        require(receiver.latest()->sequence==20 && receiver.objects()[1]==a.state && receiver.objects()[2]==b.state,"complete snapshot commits");
        // Drop one fragment of frame 21. A complete later frame must repair
        // every slot, even if a part has stopped moving in the meantime.
        send(cameraPacket(token,21)); send(packet(token,21,{updated},true)); receiver.poll();
        require(receiver.latest()->sequence==20 && receiver.objects()[1]==a.state,"lost fragment holds complete frame");
        auto visible=b; visible.state.visible=true; visible.state.matrix[13]=5;
        send(packet(token,22,{visible},true)); send(packet(token,22,{visible},true));
        send(packet(token,21,{b},true)); send(packet(token,22,{updated},true)); receiver.poll();
        require(receiver.latest()->sequence==20 && !receiver.objects()[2].visible,"reordered objects wait for their own camera");
        send(cameraPacket(token,22)); receiver.poll();
        require(receiver.latest()->sequence==22 && receiver.gaps()==1 && receiver.objects()[1]==updated.state && receiver.objects()[2]==visible.state,"later full snapshot repairs dropped frame");
        send(packet(token,21,{a,b},true)); receiver.poll();
        require(receiver.objects()[1]==updated.state && receiver.latest()->sequence==22,"late snapshot cannot rewind");
        // The camera-only mode still consumes the new camera packet directly.
        LiveReceiver cameraOnly(0,token); to.sin_port=htons(cameraOnly.localPort());
        send(cameraPacket(token,5)); send(packet(token,5,{a,b},true)); cameraOnly.poll();
        require(cameraOnly.latest() && cameraOnly.latest()->sequence==5 && cameraOnly.objectRejected()==0,"camera-only fallback on V2");
        std::cout<<"Dynamic object metadata, packet validation, transformed bounds, UDP loopback and coherent snapshots passed\n";
        return 0;
    } catch(const std::exception& e){std::cerr<<e.what()<<'\n'; return 1;}
}
