#include "live.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <unordered_set>

namespace aldente {
namespace {
constexpr char magic[] = "ALDOBJ01";
uint32_t readU32(std::span<const uint8_t> bytes, size_t& offset) {
    uint32_t value=0;
    for (unsigned i=0;i<4;++i) value |= uint32_t(bytes[offset++]) << (8*i);
    return value;
}
std::string tokenText(const CaptureToken& token) {
    constexpr char digits[]="0123456789abcdef";
    std::string result;
    for(auto byte:token) { result+=digits[byte>>4]; result+=digits[byte&15]; }
    return result;
}
bool validMatrix(const ObjectMatrix& m) {
    for(float f:m) if(!std::isfinite(f) || std::abs(f)>1e7f) return false;
    // Reject projective and singular transformations, which cannot transform
    // normals or affine bounding boxes correctly.
    if(std::abs(m[3])>1e-4f || std::abs(m[7])>1e-4f ||
       std::abs(m[11])>1e-4f || std::abs(m[15]-1)>1e-4f) return false;
    const double determinant=double(m[0])*(double(m[5])*m[10]-double(m[9])*m[6])
        -double(m[4])*(double(m[1])*m[10]-double(m[9])*m[2])
        +double(m[8])*(double(m[1])*m[6]-double(m[5])*m[2]);
    return std::abs(determinant)>1e-10;
}
}
std::optional<ObjectCapture> loadObjectCapture(const std::filesystem::path& capture,
    uint32_t indexCount,const CaptureToken& token) {
    auto path=capture; path += ".objects";
    if(!std::filesystem::exists(path)) return {}; // 0.0.3 capture
    std::ifstream input(path);
    std::string header, text, extra;
    uint32_t count=0;
    if(!(input>>header>>text>>count) || header!=magic || text!=tokenText(token) || count>maxLiveObjects)
        throw std::runtime_error("Invalid dynamic object metadata: "+path.string());
    ObjectCapture result;
    result.ranges.reserve(count);
    std::unordered_set<int32_t> instanceIds;
    for(uint32_t slot=1;slot<=count;++slot) {
        ObjectRange range; int32_t instanceId; unsigned player;
        if(!(input>>range.slot>>instanceId>>range.first>>range.count>>player) || range.slot!=slot ||
           !instanceIds.insert(instanceId).second || player>1 || range.first%3 || range.count%3 ||
           (!range.count && range.first) || uint64_t(range.first)+range.count>indexCount)
            throw std::runtime_error("Invalid dynamic object interval: "+path.string());
        range.player=player!=0;
        result.ranges.push_back(range);
    }
    if(input>>extra) throw std::runtime_error("Unexpected dynamic metadata");
    auto sorted=result.ranges;
    std::sort(sorted.begin(),sorted.end(),[](auto& a,auto& b){return a.first<b.first;});
    uint32_t end=0;
    for(const auto& range:sorted) if(range.count) {
        if(range.first<end) throw std::runtime_error("Overlapping dynamic intervals");
        end=range.first+range.count;
    }
    return result;
}
std::vector<uint32_t> classifyObjectDraws(std::vector<DrawRange>& draws,
    const ObjectCapture& capture,bool includePlayer) {
    std::vector<ObjectRange> ranges;
    for(const auto& r:capture.ranges) if(r.count && (includePlayer || !r.player)) ranges.push_back(r);
    std::sort(ranges.begin(),ranges.end(),[](auto& a,auto& b){return a.first<b.first;});
    std::vector<DrawRange> split;
    std::vector<uint32_t> slots;
    size_t r=0;
    for(const auto& draw:draws) {
        uint32_t first=draw.first, end=first+draw.count;
        while(first<end) {
            while(r<ranges.size() && ranges[r].first+ranges[r].count<=first) ++r;
            uint32_t slot=0, next=end;
            if(r<ranges.size()) {
                const auto& range=ranges[r];
                if(first>=range.first) { slot=range.slot; next=std::min(end,range.first+range.count); }
                else next=std::min(end,range.first);
            }
            auto part=draw; part.first=first; part.count=next-first;
            split.push_back(part); slots.push_back(slot); first=next;
        }
    }
    draws=std::move(split);
    return slots;
}
std::optional<ObjectPacket> decodeObjectPacket(std::span<const uint8_t> bytes,
    const CaptureToken& token,uint32_t slotCount) {
    if(bytes.size()<32 || bytes.size()>maxObjectPacketSize || (std::memcmp(bytes.data(),magic,8)!=0 && std::memcmp(bytes.data(),"ALDOBJ02",8)!=0) ||
       !std::equal(token.begin(),token.end(),bytes.begin()+8)) return {};
    size_t offset=24;
    ObjectPacket packet;
    packet.sequence=readU32(bytes,offset);
    uint32_t count=readU32(bytes,offset);
    if(!count || count>16 || bytes.size()!=32+count*objectRecordSize) return {};
    packet.updates.reserve(count);
    for(uint32_t i=0;i<count;++i) {
        ObjectUpdate update;
        update.slot=readU32(bytes,offset);
        uint32_t visible=readU32(bytes,offset);
        if(!update.slot || update.slot>slotCount || visible>1) return {};
        if(std::any_of(packet.updates.begin(),packet.updates.end(),[&](const auto& u){return u.slot==update.slot;})) return {};
        update.state.visible=visible!=0;
        for(auto& f:update.state.matrix) f=std::bit_cast<float>(readU32(bytes,offset));
        if(!validMatrix(update.state.matrix)) return {};
        packet.updates.push_back(update);
    }
    return packet;
}
}
