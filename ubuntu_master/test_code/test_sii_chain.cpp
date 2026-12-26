// Offline only. From ubuntu_master:
// g++ -std=c++17 -Wall -Wextra -Itest_code/mock_sii -Icode/native test_code/test_sii_chain.cpp code/native/soem_sii.cpp -o test_sii_chain
#include "soem_sii.hpp"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <iostream>

namespace {
using Bytes = std::vector<uint8_t>;
void word(Bytes& img, unsigned off, uint16_t value) {
    img.at(off) = uint8_t(value);
    img.at(off+1) = uint8_t(value >> 8);
}
Bytes reference() {
    Bytes img(2048, 0xff);
    std::fill_n(img.begin(), 128, 0);
    word(img,0,0x0e05); word(img,2,0x4403); word(img,4,10);
    uint8_t crc=0xff;
    for (unsigned i=0; i<14; ++i) {
        crc ^= img[i];
        for (int b=0; b<8; ++b) crc = uint8_t((crc<<1)^((crc&128)?7:0));
    }
    img[14]=crc;
    word(img,16,0xfffe); word(img,18,0xffff); word(img,20,0x5447);
    word(img,22,0x4c49); word(img,26,2);
    word(img,48,0x1000); word(img,50,128); word(img,52,0x1080);
    word(img,54,128); word(img,56,4); word(img,124,15);
    word(img,128,ECT_SII_SM); word(img,130,16);
    constexpr uint16_t start[] = {0x1000,0x1080,0x1100,0x1400};
    constexpr uint16_t size[] = {128,128,16,4};
    constexpr uint8_t control[] = {0x26,0x22,0x64,0x20};
    for (unsigned i=0; i<4; ++i) {
        auto p=132+8*i;
        word(img,p,start[i]); word(img,p+2,size[i]); word(img,p+4,control[i]);
        img[p+6]=1; img[p+7]=uint8_t(i+1);
    }
    return img;
}
struct Node {
    uint16_t type=0x11, state=EC_STATE_INIT, owner=1, latch=0, address=0, lost=0;
    uint16_t flags=EC_ESTAT_R64, pdi=5;
    bool watchdog=false, fail_read=false;
    unsigned off=0, reads=0, commands=0;
    Bytes image=reference();
    std::vector<unsigned> writes;
};
std::vector<Node> nodes;
bool detach_after_latch=false;
void reset() {
    nodes.assign(2, Node{});
    nodes[0].state=EC_STATE_PRE_OP;
    nodes[0].address=0x1001;
    // Station A is already configured. B has a different identity and category.
    nodes[1].image[16]=0;
    nodes[1].image[144]=0;
}
} // namespace

int ecx_BRD(ecx_portt*, uint16_t pos, uint16_t reg, uint16_t len, void* data, int) {
    assert(pos==0 && reg==ECT_REG_TYPE && len==2);
    std::memcpy(data, &nodes.at(0).type, 2);
    return int(nodes.size());
}
int ecx_APRD(ecx_portt*, uint16_t pos, uint16_t reg, uint16_t len, void* data, int) {
    auto& n=nodes.at(uint16_t(0-pos));
    uint32_t val{};
    switch (reg) {
        case ECT_REG_TYPE: val=n.type; break;
        case ECT_REG_STADR: val=n.address; break;
        case ECT_REG_DLSTAT: val=0x2500; break;
        case ECT_REG_LLCNT: val=n.lost; break;
        case ECT_REG_PDICTL: val=n.pdi; break;
        case ECT_REG_ALSTAT:
            val=n.state;
            if (n.watchdog) n.state=EC_STATE_SAFE_OP|EC_STATE_ERROR;
            break;
        case ECT_REG_ALSTATCODE: val=0x001b; break;
        case ECT_REG_EEPCFG: val=n.owner; break;
        case ECT_REG_EEPSTAT: val=n.flags; break;
        case ECT_REG_EEPDAT:
            if (n.fail_read) return 0;
            assert(n.off+len<=n.image.size() && len==((n.flags&EC_ESTAT_R64)?8:4) && !n.owner);
            ++n.reads;
            std::memcpy(data,n.image.data()+n.off,len);
            return 1;
        default: assert(false);
    }
    assert(len<=sizeof(val));
    std::memcpy(data, &val, len);
    return 1;
}
int ecx_APWR(ecx_portt*, uint16_t pos, uint16_t reg, uint16_t len, void* data, int) {
    auto& n=nodes.at(uint16_t(0-pos));
    ++n.commands;
    uint16_t req[3]{};
    if (len>sizeof(req)) return 0;
    std::memcpy(req, data, len);
    switch (reg) {
        case ECT_REG_EEPCFG: assert(len==1); n.owner=(n.owner&0xff00)|req[0]; break;
        case ECT_REG_EEPDAT:
            assert(len==2 && !n.owner);
            n.latch=req[0];
            if (detach_after_latch) ++nodes[0].lost;
            break;
        case ECT_REG_EEPCTL:
            assert(len==6 && !n.owner);
            n.off=2u*req[1];
            if (req[0]==EC_ECMD_WRITE) {
                n.writes.push_back(n.off);
                word(n.image,n.off,n.latch);
            } else assert(req[0]==EC_ECMD_READ);
            break;
        default: assert(false);
    }
    return 1;
}

int main() {
    ecx_contextt ctx{};
    std::string why;
    Bytes tmp;
    const auto desired=reference();
    using lustage::SiiSession;
    using lustage::preflight_control;
    reset();
    assert(!preflight_control(ctx,why) && why.find("slave 2: SII")!=std::string::npos);
    assert(nodes[0].owner==1 && nodes[1].owner==1);
    assert(nodes[0].writes.empty() && nodes[1].writes.empty());
    nodes.pop_back();
    nodes[0].flags=0;
    nodes[0].owner=0;
    assert(preflight_control(ctx,why)==1 && nodes[0].owner==0);
    reset();
    nodes[1].image=desired;
    assert(preflight_control(ctx,why)==2);
    nodes[0].image[52]^=1;
    assert(!preflight_control(ctx,why) && why.find("slave 1: SII")!=std::string::npos);
    nodes[0].image=desired;
    nodes[0].fail_read=true;
    assert(!preflight_control(ctx,why) && nodes[0].owner==1);
    nodes[0].fail_read=false;
    nodes[0].state=EC_STATE_OPERATIONAL;
    nodes[0].watchdog=true;
    assert(preflight_control(ctx,why)==2 && nodes[0].state==(EC_STATE_SAFE_OP|EC_STATE_ERROR));
    assert(!SiiSession{}.scan(ctx,why)); // Recovery is only for control.
    reset();
    nodes[1].state=EC_STATE_OPERATIONAL;
    assert(!preflight_control(ctx,why) && why.find("still in OP")!=std::string::npos);
    assert(!nodes[0].commands && !nodes[1].commands);
    nodes[1].state=EC_STATE_INIT;
    nodes[1].pdi=0;
    assert(!preflight_control(ctx,why) && !nodes[0].commands && !nodes[1].commands);
    reset();
    nodes[1].state=0x11;
    assert(!SiiSession{}.scan(ctx, why));
    assert(why.find("slave 2")!=std::string::npos && why.find("0x001b")!=std::string::npos);
    reset();
    nodes[1].type=0x12;
    assert(!SiiSession{}.scan(ctx, why));
    reset();
    SiiSession order;
    assert(order.scan(ctx, why));
    std::swap(nodes[0],nodes[1]);
    assert(!order.backup(ctx,1,tmp,why));
    std::swap(nodes[0],nodes[1]);
    assert(!order.backup(ctx,1,tmp,why)); // Sticky chain-change interlock.
    SiiSession count;
    assert(count.scan(ctx, why));
    nodes.pop_back();
    assert(!count.backup(ctx,1,tmp,why) && !nodes[0].commands);
    reset();
    SiiSession s;
    assert(s.scan(ctx, why) && s.count()==2);
    assert(!s.backup(ctx,2,tmp,why) && !s.program(ctx,1,desired,why));
    nodes[1].owner=0x101;
    assert(!s.backup(ctx,1,tmp,why) && nodes[1].owner==0x101);
    nodes[1].owner=1;
    why.clear();
    assert(s.backup(ctx,1,tmp,why) && tmp==nodes[1].image && nodes[1].owner==1);
    assert(!s.program(ctx,0,desired,why));
    auto invalid=desired;
    invalid[28]^=1; // Preserve device serial.
    assert(!s.program(ctx,1,invalid,why));
    nodes[1].image[20]^=1;
    assert(!s.program(ctx,1,desired,why) && nodes[1].writes.empty());
    nodes[1].image[20]^=1;
    why.clear();
    assert(s.program(ctx,1,desired,why) && nodes[1].image==desired);
    assert(nodes[1].owner==1 && (nodes[1].writes==std::vector<unsigned>{144,16}));
    assert(nodes[1].reads==6*256); // Backup twice, two prechecks, postcheck twice.
    assert(!s.program(ctx,1,desired,why) && nodes[1].writes.size()==2);
    assert(!nodes[0].commands && nodes[0].image==desired);
    reset();
    SiiSession interrupted;
    assert(interrupted.scan(ctx,why) && interrupted.backup(ctx,1,tmp,why));
    detach_after_latch=true;
    assert(!interrupted.program(ctx,1,desired,why));
    assert(nodes[1].writes.empty() && !nodes[0].commands);
    std::cout << "SII chain isolation checks passed\n";
}
