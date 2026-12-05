#include "skins.hpp"
#include <bit>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
using namespace aldente;
namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
void u32(std::vector<uint8_t>& b,uint32_t v){for(int i=0;i<4;i++)b.push_back(uint8_t(v>>(i*8)));}
std::vector<uint8_t> packet(const CaptureToken& token,uint32_t seq,uint32_t start,float x,uint32_t slot=1) {
    std::vector<uint8_t> b{'A','L','D','S','K','I','N','1'};
    b.insert(b.end(),token.begin(),token.end());
    const uint32_t total=50,n=start==0?48:2;
    for(auto v:{seq,slot,total,start,n})u32(b,v);
    for(uint32_t i=0;i<n;++i)for(float f:{x+float(start+i),2.f,3.f,0.f,1.f,0.f})u32(b,std::bit_cast<uint32_t>(f));
    return b;
}
}
int main(){try{
    CaptureToken token{}; token[0]=42;
    SkinAssembler a(token,{{1,100,50}});
    require(a.ingest(packet(token,10,48,100)),"out of order final chunk");
    require(a.completed()==0,"partial pose not published");
    require(a.ingest(packet(token,10,48,100)),"duplicate chunk");
    require(a.ingest(packet(token,10,0,100)),"complete pose");
    require(a.completed()==1 && a.poses()[0].vertices[49].position[0]==149,"correct remap order");
    require(a.ingest(packet(token,11,0,200)),"next incomplete pose");
    require(a.poses()[0].vertices[0].position[0]==100,"last complete pose retained");
    require(a.ingest(packet(token,10,48,999)) && a.completed()==1,"old frame ignored");
    require(a.ingest(packet(token,12,48,300)),"new frame replaces incomplete frame");
    require(a.ingest(packet(token,12,0,300)) && a.completed()==2 && a.poses()[0].vertices[0].position[0]==300,"loss recovery");
    auto wrong=token;wrong[0]++;
    require(!a.ingest(packet(wrong,13,0,10)),"wrong token");
    auto shortPacket=packet(token,13,0,10);shortPacket.pop_back();
    require(!a.ingest(shortPacket),"truncated data");
    require(!a.ingest(packet(token,13,0,std::numeric_limits<float>::quiet_NaN())),"invalid float");
    require(a.ingest(packet(token,13,0,0,2)) && a.completed()==2,"unregistered slot ignored");
    auto file=std::filesystem::temp_directory_path()/("aldente-skins-"+std::to_string(getpid())+".ald");
    auto sidecar=file;sidecar+=".skins";
    struct Cleanup {std::filesystem::path p;~Cleanup(){std::error_code e;std::filesystem::remove(p,e);}} cleanup{sidecar};
    Scene scene;scene.vertices.resize(150);scene.indices={100,101,149};
    ObjectCapture objects{{{1,0,3,true}}};
    require(loadSkinRanges(file,scene,objects,token,true).empty(),"old capture fallback");
    {std::ofstream out(sidecar);out<<"ALDSKIN1\n2a000000000000000000000000000000\n1\n1 100 50\n";}
    require(loadSkinRanges(file,scene,objects,token,true).size()==1,"manifest read");
    require(loadSkinRanges(file,scene,objects,token,false).empty(),"player disabled");
    scene.indices[0]=0;bool rejected=false;
    try{loadSkinRanges(file,scene,objects,token,true);}catch(const std::runtime_error&){rejected=true;}
    require(rejected,"wrong vertex range rejected");
    // Bind an ephemeral port to avoid collisions, then exercise actual UDP.
    SkinReceiver receiver(0,token,{{1,100,50}});
    const int fd=socket(AF_INET,SOCK_DGRAM,0);require(fd>=0,"sender socket");
    sockaddr_in dest{};dest.sin_family=AF_INET;dest.sin_addr.s_addr=htonl(INADDR_LOOPBACK);dest.sin_port=htons(receiver.localPort());
    for(uint32_t start:{48u,0u}) {auto b=packet(token,20,start,400);require(sendto(fd,b.data(),b.size(),0,reinterpret_cast<sockaddr*>(&dest),sizeof(dest))==static_cast<ssize_t>(b.size()),"UDP send");}
    close(fd); receiver.poll();require(receiver.completed()==1,"actual UDP receive");
    std::cout<<"Skin stream tests passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
