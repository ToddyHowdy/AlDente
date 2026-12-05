#include "skins.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <cerrno>

namespace aldente {
namespace {
constexpr char magic[]="ALDSKIN1";
constexpr size_t headerSize=44;
uint32_t read32(std::span<const uint8_t> b,size_t& pos) {
    uint32_t result=0;
    for(unsigned i=0;i<4;++i) result|=uint32_t(b[pos++])<<(8*i);
    return result;
}
std::string tokenText(const CaptureToken& token) {
    constexpr char digits[]="0123456789abcdef";
    std::string text;
    for(auto byte:token) {text+=digits[byte>>4]; text+=digits[byte&15];}
    return text;
}
bool newer(uint32_t a,uint32_t b) {return a!=b && uint32_t(a-b)<0x80000000u;}
}
std::vector<SkinRange> loadSkinRanges(const std::filesystem::path& capture,const Scene& scene,
    const ObjectCapture& objects,const CaptureToken& token,bool includePlayer) {
    auto path=capture; path += ".skins";
    if(!std::filesystem::exists(path)) return {};
    std::ifstream in(path);
    std::string header,id,extra; uint32_t count;
    if(!(in>>header>>id>>count) || header!=magic || id!=tokenText(token) || count>maxLiveObjects)
        throw std::runtime_error("Invalid skin manifest: "+path.string());
    std::vector<SkinRange> result, all;
    std::vector<bool> used(objects.ranges.size()+1);
    uint64_t total=0;
    for(uint32_t i=0;i<count;++i) {
        SkinRange r;
        if(!(in>>r.slot>>r.first>>r.count) || !r.slot || r.slot>=used.size() || used[r.slot] || !r.count ||
            uint64_t(r.first)+r.count>scene.vertices.size() || (total+=r.count)>maxSkinVertices)
            throw std::runtime_error("Invalid skin vertex range");
        used[r.slot]=true;
        const auto& object=objects.ranges[r.slot-1];
        if(object.slot!=r.slot || !object.count || uint64_t(object.first)+object.count>scene.indices.size())
            throw std::runtime_error("Skin has no matching object range");
        for(uint32_t j=0;j<object.count;++j) {
            auto v=scene.indices[object.first+j];
            if(v<r.first || v>=uint64_t(r.first)+r.count) throw std::runtime_error("Skin references another object's vertices");
        }
        all.push_back(r);
        if(includePlayer || !object.player) result.push_back(r);
    }
    if(in>>extra) throw std::runtime_error("Unexpected skin manifest data");
    std::sort(all.begin(),all.end(),[](auto a,auto b){return a.first<b.first;});
    for(size_t i=1;i<all.size();++i)
        if(uint64_t(all[i-1].first)+all[i-1].count>all[i].first) throw std::runtime_error("Overlapping skin vertex ranges");
    return result;
}
SkinAssembler::SkinAssembler(CaptureToken token,std::vector<SkinRange> ranges):token_(token),slots_(maxLiveObjects+1,-1) {
    uint64_t total=0;
    for(auto r:ranges) {
        if(!r.slot || r.slot>maxLiveObjects || slots_[r.slot]>=0 || !r.count || (total+=r.count)>maxSkinVertices)
            throw std::runtime_error("Invalid skin stream range");
        slots_[r.slot]=static_cast<int>(poses_.size());
        poses_.push_back({r,std::vector<SkinVertex>(r.count),0});
        pending_.push_back({{},std::vector<SkinVertex>(r.count),std::vector<uint8_t>((r.count+skinChunk-1)/skinChunk),0});
    }
}
bool SkinAssembler::ingest(std::span<const uint8_t> b) {
    if(b.size()<headerSize || std::memcmp(b.data(),magic,8)!=0 || !std::equal(token_.begin(),token_.end(),b.begin()+8)) return false;
    size_t pos=24;
    const auto seq=read32(b,pos), slot=read32(b,pos), total=read32(b,pos), start=read32(b,pos), count=read32(b,pos);
    if(!slot || slot>maxLiveObjects || !total || total>maxSkinVertices || start>=total || start%skinChunk ||
       count!=std::min(skinChunk,total-start) || b.size()!=headerSize+size_t(count)*24) return false;
    int index=slots_[slot];
    if(index<0) return true; // disabled player animation or unknown slot
    auto& pose=poses_[index]; auto& p=pending_[index];
    if(total!=pose.range.count) return false;
    if(p.sequence && seq!=*p.sequence && !newer(seq,*p.sequence)) return true;
    std::array<SkinVertex,skinChunk> decoded{};
    for(uint32_t i=0;i<count;++i)
        for(auto* v:{&decoded[i].position,&decoded[i].normal})
            for(float& f:*v) { f=std::bit_cast<float>(read32(b,pos)); if(!std::isfinite(f)||std::abs(f)>1e7f) return false; }
    if(!p.sequence || seq!=*p.sequence) {
        p.sequence=seq; p.received=0; std::fill(p.chunks.begin(),p.chunks.end(),0);
    }
    const size_t chunk=start/skinChunk;
    if(p.chunks[chunk]) return true;
    std::copy_n(decoded.begin(),count,p.vertices.begin()+start);
    p.chunks[chunk]=1; ++p.received;
    if(p.received==p.chunks.size()) {
        pose.vertices.swap(p.vertices); ++pose.revision; ++completed_;
    }
    return true;
}
SkinReceiver::SkinReceiver(uint16_t port,CaptureToken token,std::vector<SkinRange> ranges):assembler_(token,std::move(ranges)) {
    socket_=::socket(AF_INET,SOCK_DGRAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(socket_<0) throw std::runtime_error("Cannot create skin socket");
    int size=4*1024*1024;
    setsockopt(socket_,SOL_SOCKET,SO_RCVBUF,&size,sizeof(size));
    sockaddr_in address{}; address.sin_family=AF_INET; address.sin_addr.s_addr=htonl(INADDR_LOOPBACK); address.sin_port=htons(port);
    if(bind(socket_,reinterpret_cast<sockaddr*>(&address),sizeof(address))<0) {
        close(socket_);socket_=-1;throw std::runtime_error("Cannot bind live skin UDP port");
    }
}
SkinReceiver::~SkinReceiver(){if(socket_>=0)close(socket_);}
uint16_t SkinReceiver::localPort() const {
    sockaddr_in addr{}; socklen_t len=sizeof(addr);
    if(getsockname(socket_,reinterpret_cast<sockaddr*>(&addr),&len)<0) throw std::runtime_error("Cannot read skin socket port");
    return ntohs(addr.sin_port);
}
void SkinReceiver::poll() {
    std::array<uint8_t,headerSize+skinChunk*24+1> bytes{};
    for(unsigned i=0;i<4096;++i) {
        auto n=recv(socket_,bytes.data(),bytes.size(),0);
        if(n<0) {if(errno==EINTR) continue;break;}
        if(!assembler_.ingest(std::span(bytes.data(),static_cast<size_t>(n)))) ++rejected_;
    }
}
}
