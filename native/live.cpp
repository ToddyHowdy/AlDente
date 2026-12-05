#include "live.hpp"
#include <algorithm>
#include <bit>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>

namespace aldente {
namespace {
constexpr char magic[] = "ALDLIVE1";
uint32_t readU32(std::span<const uint8_t> b, size_t& offset) {
    uint32_t value=0;
    for (unsigned i=0;i<4;++i) value |= uint32_t(b[offset++]) << (8*i);
    return value;
}
float readFloat(std::span<const uint8_t> b,size_t& offset) {
    return std::bit_cast<float>(readU32(b,offset));
}
Pose readPose(std::span<const uint8_t> b,size_t& offset) {
    Pose pose;
    for (auto* v : {&pose.position,&pose.forward,&pose.up})
        for (auto& f:*v) f=readFloat(b,offset);
    return pose;
}
float dot(const std::array<float,3>& a,const std::array<float,3>& b) {
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}
bool validPose(const Pose& p) {
    for (const auto* v : {&p.position,&p.forward,&p.up})
        for (float f:*v) if (!std::isfinite(f) || std::abs(f)>1e7f) return false;
    const float f=dot(p.forward,p.forward), u=dot(p.up,p.up), d=dot(p.forward,p.up);
    return f>.8f && f<1.2f && u>.8f && u<1.2f && std::abs(d)<.15f;
}
int hex(char c) {
    if(c>='0'&&c<='9') return c-'0';
    if(c>='a'&&c<='f') return c-'a'+10;
    if(c>='A'&&c<='F') return c-'A'+10;
    return -1;
}
}
LiveCapture loadLiveCapture(const std::filesystem::path& capture,uint32_t indexCount) {
    auto path=capture; path += ".live";
    std::ifstream input(path);
    std::string header, token, extra; unsigned player;
    if (!(input>>header>>token>>player) || header!=magic || token.size()!=32 || player>1)
        throw std::runtime_error("Missing or invalid live capture metadata; press F8 with the current bridge and recover again: "+path.string());
    LiveCapture result;
    for(size_t i=0;i<16;++i) {
        int a=hex(token[i*2]), b=hex(token[i*2+1]);
        if(a<0 || b<0) throw std::runtime_error("Invalid live capture token");
        result.token[i]=uint8_t(a*16+b);
    }
    if(player) {
        Pose pose;
        for(auto* v:{&pose.position,&pose.forward,&pose.up})
            for(float& f:*v) if(!(input>>f)) throw std::runtime_error("Truncated player pose");
        if(!validPose(pose)) throw std::runtime_error("Invalid capture player pose");
        result.player=pose;
        uint32_t count=0, previous=0;
        if(!(input>>count) || !count || count>indexCount/3) throw std::runtime_error("Invalid player range count");
        for(uint32_t i=0;i<count;++i) {
            uint32_t first=0,length=0;
            if(!(input>>first>>length) || first<previous || !length || first%3 || length%3 || uint64_t(first)+length>indexCount)
                throw std::runtime_error("Invalid player draw interval");
            result.playerRanges.emplace_back(first,length);
            previous=first+length;
        }
    }
    if(input>>extra) throw std::runtime_error("Unexpected live metadata");
    return result;
}
std::optional<LiveFrame> decodeLiveFrame(std::span<const uint8_t> bytes,const CaptureToken& token) {
    if(bytes.size()!=livePacketSize || (std::memcmp(bytes.data(),magic,8)!=0 && std::memcmp(bytes.data(),"ALDLIVE2",8)!=0) ||
       !std::equal(token.begin(),token.end(),bytes.begin()+8)) return {};
    size_t offset=24;
    LiveFrame f;
    f.sequence=readU32(bytes,offset);
    uint32_t flags=readU32(bytes,offset);
    if(flags>1) return {};
    f.hasPlayer=flags==1;
    f.camera=readPose(bytes,offset);
    f.fov=readFloat(bytes,offset); f.nearPlane=readFloat(bytes,offset); f.farPlane=readFloat(bytes,offset);
    f.player=readPose(bytes,offset);
    if(!validPose(f.camera) || !std::isfinite(f.fov) || f.fov<1 || f.fov>175 ||
       !std::isfinite(f.nearPlane) || !std::isfinite(f.farPlane) || f.nearPlane<.0001f ||
       f.farPlane<=f.nearPlane || f.farPlane>1e7f || (f.hasPlayer && !validPose(f.player))) return {};
    return f;
}
std::vector<bool> classifyPlayerDraws(std::vector<DrawRange>& draws,const LiveCapture& capture) {
    std::vector<DrawRange> split;
    std::vector<bool> player;
    size_t r=0;
    for(const auto& draw:draws) {
        uint32_t first=draw.first, end=first+draw.count;
        while(first<end) {
            while(r<capture.playerRanges.size() && capture.playerRanges[r].first+capture.playerRanges[r].second<=first) ++r;
            bool moving=false;
            uint32_t next=end;
            if(r<capture.playerRanges.size()) {
                auto [start,length]=capture.playerRanges[r];
                moving=first>=start;
                next=std::min(end,moving?start+length:start);
            }
            auto part=draw; part.first=first; part.count=next-first;
            split.push_back(part); player.push_back(moving); first=next;
        }
    }
    draws=std::move(split);
    return player;
}
LiveReceiver::LiveReceiver(uint16_t port,CaptureToken token,uint32_t objectCount):token_(token) {
    if(objectCount>maxLiveObjects) throw std::runtime_error("Too many live objects");
    objects_.resize(objectCount+1);
    objectSequences_.resize(objectCount+1);
    pendingObjects_.resize(objectCount+1);
    pendingSeen_.resize(objectCount+1);
    socket_=::socket(AF_INET,SOCK_DGRAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(socket_<0) throw std::runtime_error("Cannot create live UDP socket: "+std::string(std::strerror(errno)));
    // A race can emit several object datagrams per game frame. Request
    // extra queue space for bursts; the kernel may clamp this value.
    int receiveBuffer=1024*1024;
    ::setsockopt(socket_,SOL_SOCKET,SO_RCVBUF,&receiveBuffer,sizeof(receiveBuffer));
    sockaddr_in local{}; local.sin_family=AF_INET; local.sin_port=htons(port); local.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if(::bind(socket_,reinterpret_cast<sockaddr*>(&local),sizeof(local))<0) {
        auto message=std::string(std::strerror(errno)); ::close(socket_); socket_=-1;
        throw std::runtime_error("Cannot bind live UDP port "+std::to_string(port)+": "+message);
    }
}
uint16_t LiveReceiver::localPort() const {
    sockaddr_in local{}; socklen_t size=sizeof(local);
    if (::getsockname(socket_,reinterpret_cast<sockaddr*>(&local),&size)<0)
        throw std::runtime_error("Cannot read live UDP port");
    return ntohs(local.sin_port);
}
LiveReceiver::~LiveReceiver(){ if(socket_>=0) ::close(socket_); }
namespace {
bool newer(uint32_t candidate,uint32_t previous) {
    const uint32_t difference=candidate-previous;
    return difference && difference<0x80000000u;
}
}
bool LiveReceiver::beginSnapshot(uint32_t sequence) {
    if(latest_ && !newer(sequence,latest_->sequence)) return false;
    if(pendingSequence_) {
        if(sequence==*pendingSequence_) return true;
        if(!newer(sequence,*pendingSequence_)) return false;
    }
    pendingSequence_=sequence;
    pendingCamera_.reset();
    pendingCount_=0;
    std::fill(pendingSeen_.begin(),pendingSeen_.end(),0);
    return true;
}
void LiveReceiver::publishCamera(const LiveFrame& frame) {
    if(latest_) {
        if(!newer(frame.sequence,latest_->sequence)) { ++rejected_; return; }
        gaps_+=frame.sequence-latest_->sequence-1;
    }
    latest_=frame; received_=Clock::now(); ++accepted_;
}
void LiveReceiver::publishSnapshot() {
    if(!pendingCamera_ || pendingCount_!=objects_.size()-1) return;
    // A snapshot is independent of every preceding one, so even a missing
    // frame cannot leave an individual kart part at an older transform.
    objects_.swap(pendingObjects_);
    seenObjects_=pendingCount_;
    objectUpdates_+=pendingCount_;
    publishCamera(*pendingCamera_);
    pendingSequence_.reset();
    pendingCamera_.reset();
}
void LiveReceiver::poll() {
    // Drain queued packets, keeping the newest complete snapshot. Cap work per
    // render frame so a misbehaving local sender cannot starve the renderer.
    std::array<uint8_t,maxObjectPacketSize+1> bytes{};
    for(int i=0;i<512;++i) {
        auto n=::recv(socket_,bytes.data(),bytes.size(),0);
        if(n<0) { if(errno==EINTR) continue; break; }
        auto payload=std::span(bytes.data(),size_t(n));
        const bool snapshotObjects=payload.size()>=8 && std::memcmp(payload.data(),"ALDOBJ02",8)==0;
        if(snapshotObjects || (payload.size()>=8 && std::memcmp(payload.data(),"ALDOBJ01",8)==0)) {
            // Camera-only and legacy captures can ignore object datagrams.
            if(objects_.size()==1) continue;
            auto packet=decodeObjectPacket(payload,token_,static_cast<uint32_t>(objects_.size()-1));
            if(!packet) { ++objectRejected_; continue; }
            if(snapshotObjects) {
                if(!beginSnapshot(packet->sequence)) continue;
                for(const auto& update:packet->updates) {
                    if(!pendingSeen_[update.slot]) {
                        pendingSeen_[update.slot]=1;
                        ++pendingCount_;
                    }
                    pendingObjects_[update.slot]=update.state;
                }
                publishSnapshot();
                continue;
            }
            for(const auto& update:packet->updates) {
                auto& sequence=objectSequences_[update.slot];
                if(sequence) {
                    const uint32_t difference=packet->sequence-*sequence;
                    if(!difference || difference>=0x80000000u) continue;
                } else ++seenObjects_;
                sequence=packet->sequence;
                objects_[update.slot]=update.state; ++objectUpdates_;
            }
            continue;
        }
        auto frame=decodeLiveFrame(payload,token_);
        if(!frame) { ++rejected_; continue; }
        if(objects_.size()>1 && std::memcmp(payload.data(),"ALDLIVE2",8)==0) {
            if(!beginSnapshot(frame->sequence)) continue;
            pendingCamera_=*frame;
            publishSnapshot();
        } else publishCamera(*frame);
    }
}
double LiveReceiver::ageMs() const {
    if(!latest_) return std::numeric_limits<double>::infinity();
    return std::chrono::duration<double,std::milli>(Clock::now()-received_).count();
}
}
