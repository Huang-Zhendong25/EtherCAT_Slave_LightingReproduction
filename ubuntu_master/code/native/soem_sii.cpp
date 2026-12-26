// ET1100 维护接口。整链停止周期输出后，按物理站序选定一站。
// 使用 AP 命令逐次检查 WKC。ecx_readeepromAP 只返回数据值，无法
// 区分合法的全零 EEPROM 数据和传输失败，因此这里检查每个命令。
#include "soem_sii.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <functional>
#include <thread>

namespace lustage {
namespace {
using Bytes = std::vector<uint8_t>;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr std::size_t size_bytes = 2048;
uint16_t u16(const Bytes& b, std::size_t p) {
    return uint16_t(b[p]) | (uint16_t(b[p+1]) << 8);
}
uint32_t u32(const Bytes& b, std::size_t p) {
    return u16(b, p) | (uint32_t(u16(b, p+2)) << 16);
}

bool profile_ok(const Bytes& b) {
    return u32(b,16) == 0xfffffffeU && u32(b,20) == 0x4c495447U &&
           u32(b,24) == 0x00020000U && u16(b,48) == 0x1000 &&
           u16(b,50) == 128 && u16(b,52) == 0x1080 &&
           u16(b,54) == 128 && (u16(b,56) & 4);
}

using Snapshot = std::array<uint16_t,7>;
enum Field { Address, Alias, Link, Lost01, Lost23, State, Pdi };
bool read_esc(ecx_contextt& ctx, uint16_t pos, Snapshot& id, uint16_t& type) {
    const auto rd = [&](uint16_t reg, uint16_t* out, uint16_t len = 2) {
        return ecx_APRD(&ctx.port, pos, reg, len, out, EC_TIMEOUTRET) == 1;
    };
    if (!rd(ECT_REG_TYPE, &type) || !rd(ECT_REG_STADR, &id[Address], 4) ||
        !rd(ECT_REG_DLSTAT, &id[Link]) || !rd(ECT_REG_LLCNT, &id[Lost01], 4) ||
        !rd(ECT_REG_ALSTAT, &id[State]) || !rd(ECT_REG_PDICTL, &id[Pdi]))
        return false;
    id[Link] &= 0xfff0;
    return true;
}

bool header_ok(const Bytes& b) {
    constexpr uint8_t cfg[] = {5, 14, 3, 0x44, 10, 0, 0, 0};
    if (b.size() != size_bytes || u16(b, 124) != 15 ||
        !std::equal(std::begin(cfg), std::end(cfg), b.begin())) return false;
    uint8_t crc = 0xff;
    for (int j = 0; j < 14; ++j) {
        crc ^= b[j];
        for (int bit = 0; bit < 8; ++bit)
            crc = uint8_t((crc << 1) ^ ((crc & 128) ? 7 : 0));
    }
    return b[14] == crc;
}

// 只接受 2 KiB 同型号配置。控制页、序列号、别名等由原始备份保留。
bool candidate_ok(const Bytes& b, const Bytes& old) {
    if (!header_ok(b) || !header_ok(old)) return false;
    for (std::size_t j = 0; j < 128; ++j)
        if ((j < 16 || (j >= 28 && j < 48) || j >= 58) && b[j] != old[j])
            return false;
    if (!profile_ok(b) || u16(b,56) != 4) return false;
    bool sm = false;
    for (std::size_t p = 128; p + 2 <= b.size();) {
        const auto type = u16(b,p);
        if (type == 0xffff) return sm;
        if (p + 4 > b.size()) return false;
        const std::size_t len = 2u * u16(b,p+2);
        p += 4;
        if (!len || p + len > b.size()) return false;
        if (type == ECT_SII_SM) {
            if (sm || len != 32) return false;
            constexpr uint16_t start[] = {0x1000,0x1080,0x1100,0x1400};
            constexpr uint16_t size[] = {128,128,16,4};
            constexpr uint8_t control[] = {0x26,0x22,0x64,0x20};
            for (unsigned j = 0; j < 4; ++j) {
                const auto a = p + 8*j;
                if (u16(b,a) != start[j] || u16(b,a+2) != size[j] ||
                    b[a+4] != control[j] || !(b[a+6] & 1) || b[a+7] != j+1)
                    return false;
            }
            sm = true;
        }
        p += len;
    }
    return false;
}

struct Access {
    ecx_contextt& ctx;
    std::string& why;
    const uint16_t pos;
    const std::function<bool()> unchanged;
    uint8_t previous = 0;
    bool restore = false;

    bool error(const char* msg) {
        if (why.empty()) why = msg;
        return false;
    }
    bool rd(uint16_t addr, void* out, uint16_t n) {
        return ecx_APRD(&ctx.port, pos, addr, n, out, EC_TIMEOUTRET) == 1 ||
               error("SII read WKC error");
    }
    bool wr(uint16_t addr, void* data, uint16_t n) {
        return ecx_APWR(&ctx.port, pos, addr, n, data, EC_TIMEOUTRET) == 1 ||
               error("SII command WKC error");
    }

    bool acquire() {
        if (!rd(ECT_REG_EEPCFG, &previous, 1) || !unchanged()) return false;
        previous &= 1;
        restore = true;
        uint8_t owner = 0;
        // 不抢占 PDI 正在使用的 EEPROM。
        if (!wr(ECT_REG_EEPCFG, &owner, 1)) return false;
        uint16_t bits{};
        return (rd(ECT_REG_EEPCFG, &bits, 2) && !(bits & 0x0101)) ||
               error("EEPROM held by PDI");
    }
    bool release() {
        if (!restore) return true;
        restore = false;
        return unchanged() && wr(ECT_REG_EEPCFG, &previous, 1);
    }
    ~Access() { if (restore) release(); }

    bool ready(uint16_t& status) {
        const auto deadline = Clock::now() + 30ms;
        do {
            if (!rd(ECT_REG_EEPSTAT, &status, 2)) return false;
            if (!(status & EC_ESTAT_BUSY))
                return !(status & EC_ESTAT_EMASK) || error("ET1100 EEPROM error flags");
            std::this_thread::sleep_for(200us);
        } while (Clock::now() < deadline);
        return error("ET1100 EEPROM busy timeout");
    }

    bool command(uint16_t op, std::size_t offset, uint16_t& status) {
        uint16_t request[] = {op, uint16_t(offset/2), 0};
        if (!wr(ECT_REG_EEPCTL, request, sizeof(request))) return false;
        std::this_thread::sleep_for(op == EC_ECMD_WRITE ? 400us : 200us);
        return ready(status);
    }

    bool read_profile(Bytes& profile) {
        // 两段各 12 字节。64 位接口每段读 16 字节，末尾多读的字段不参与判定。
        profile.assign(64, 0);
        uint16_t status{};
        if (!ready(status)) return false;
        const uint16_t chunk = (status & EC_ESTAT_R64) ? 8 : 4;
        for (const unsigned start : {16u,48u})
            for (unsigned off = start; off < start+12; off += chunk)
                if (!command(EC_ECMD_READ, off, status) ||
                    !rd(ECT_REG_EEPDAT, profile.data()+off, chunk)) return false;
        return true;
    }

    bool read_all(Bytes& result) {
        result.assign(size_bytes, 0);
        uint16_t status{};
        if (!ready(status)) return false;
        const uint16_t chunk = (status & EC_ESTAT_R64) ? 8 : 4;
        for (std::size_t off = 0; off < result.size(); off += chunk) {
            if (!command(EC_ECMD_READ, off, status) ||
                !rd(ECT_REG_EEPDAT, result.data() + off, chunk)) return false;
            if (off + chunk == 128 && u16(result,124) != 15)
                return error("only EEPROMs declaring 2048 bytes are supported");
        }
        return true;
    }
    bool verify(const Bytes& expected) {
        Bytes actual;
        return read_all(actual) &&
               (expected == actual || error("SII readback differs"));
    }
    bool put_word(std::size_t off, uint16_t word) {
        uint16_t status{};
        if (!ready(status) || !unchanged() || !wr(ECT_REG_EEPDAT, &word, 2) ||
            !unchanged() ||
            !command(EC_ECMD_WRITE, off, status)) return false;
        // 留给 EEPROM 内部写周期，后续完整双读确认。
        std::this_thread::sleep_for(6ms);
        return true;
    }
};
} // namespace

int preflight_control(ecx_contextt& ctx, std::string& why) {
    why.clear();
    const auto count = [&] {
        uint16_t type{};
        return ecx_BRD(&ctx.port, 0, ECT_REG_TYPE, 2, &type, EC_TIMEOUTSAFE);
    };
    const int n = count();
    if (n <= 0 || n >= EC_MAXSLAVE) {
        why = "no ET1100 chain or invalid node count";
        return 0;
    }
    std::vector<Snapshot> nodes(n);
    auto station = [](int i) { return "slave " + std::to_string(i+1) + ": "; };
    // 先查完整条链，再借用任一 EEPROM 接口。旧控制会话若刚意外中断，
    // 等待 10 ms SM 看门狗退级。持续 OP 可能由其他主站控制，禁止接管。
    const auto deadline = Clock::now() + 100ms;
    for (int i = 0; i < n; ++i) {
        const auto pos = uint16_t(0 - i);
        auto& id = nodes[i];
        uint16_t type{};
        for (;;) {
            if (!read_esc(ctx,pos,id,type) || type != 0x0011 || (id[Pdi] & 255) != 5) {
                why = station(i) + "require ET1100 SPI device with valid ESC register WKC";
                return 0;
            }
            if ((id[State] & 15) != EC_STATE_OPERATIONAL) break;
            if (Clock::now() >= deadline) {
                why = station(i) + "still in OP, stop cyclic control before reconnecting";
                return 0;
            }
            std::this_thread::sleep_for(2ms);
        }
    }
    // 控制模式允许从 SAFE-OP 和带错误位的停机状态恢复，维护模式另行严格限制。
    const auto unchanged = [&](int i) {
        Snapshot now{};
        uint16_t type{};
        if (!read_esc(ctx,uint16_t(0-i),now,type) || type != 0x0011 ||
            (now[State] & 15) == EC_STATE_OPERATIONAL) return false;
        now[State] = nodes[i][State];
        return now == nodes[i];
    };
    for (int i = 0; i < n; ++i) {
        std::string issue;
        Bytes profile;
        bool ok;
        {
            Access io{ctx,issue,uint16_t(0-i),[&]{ return unchanged(i); }};
            ok = io.acquire() && io.read_profile(profile);
            if (!io.release()) ok = false;
        }
        if (!ok) {
            why = station(i) + "SII preflight failed: " +
                  (issue.empty() ? "station or link changed" : issue);
            return 0;
        }
        if (!profile_ok(profile)) {
            why = station(i) + "SII identity or mailbox mismatch, inspect EEPROM in maintenance";
            return 0;
        }
    }
    for (int i = 0; i < n; ++i) {
        if (!unchanged(i)) {
            why = station(i) + "station or link changed during SII preflight";
            return 0;
        }
    }
    if (count() != n) {
        why = "station count changed during SII preflight";
        return 0;
    }
    return n;
}

bool SiiSession::scan(ecx_contextt& ctx, std::string& why) {
    return stations_.empty() && check(ctx, why, true) && check(ctx, why);
}

bool SiiSession::check(ecx_contextt& ctx, std::string& why, bool initial) {
    if (changed_) {
        if (why.empty()) why = "maintenance chain changed, reconnect";
        return false;
    }
    uint16_t type{};
    const int n = ecx_BRD(&ctx.port, 0, ECT_REG_TYPE, 2, &type, EC_TIMEOUTSAFE);
    if (n <= 0 || n >= EC_MAXSLAVE || (!initial && std::size_t(n) != count())) {
        changed_ = true;
        why = initial ? "no ET1100 chain or invalid node count" :
                        "maintenance station count changed, reconnect";
        return false;
    }
    if (initial) stations_.resize(n);
    for (int i = 0; i < n; ++i) {
        const auto pos = uint16_t(0 - i);
        const auto fail = [&](const std::string& error) {
            changed_ = true;
            why = "slave " + std::to_string(i+1) + ": " + error;
            return false;
        };
        // 未配置的多块 ESC 可能站地址和别名均为零。并查端口状态和断链计数，
        // 遇变更即锁住会话。这些寄存器不是唯一 ID，维护中仍严禁换线或断电。
        Snapshot id{};
        if (!read_esc(ctx,pos,id,type))
            return fail("maintenance ESC register WKC error, reconnect");
        if (type != 0x0011) return fail("maintenance requires ET1100");
        if (id[State] != EC_STATE_INIT && id[State] != EC_STATE_PRE_OP) {
            uint16_t code{};
            if (ecx_APRD(&ctx.port,pos,ECT_REG_ALSTATCODE,2,&code,EC_TIMEOUTRET) != 1)
                return fail("cannot read AL status code");
            char msg[128]{};
            std::snprintf(msg, sizeof(msg),
                          "maintenance requires INIT or PRE-OP (AL 0x%04x, code 0x%04x)",
                          unsigned(id[State]), unsigned(code));
            return fail(msg);
        }
        if (initial) stations_[i].identity = id;
        else if (stations_[i].identity != id)
            return fail("maintenance station, link or AL state changed, reconnect");
    }
    return true;
}

bool SiiSession::backup(ecx_contextt& ctx, std::size_t index, Bytes& data, std::string& why) {
    if (index >= count() || !check(ctx, why)) return false;
    auto& saved = stations_[index].saved;
    saved.clear();
    Access io{ctx,why,uint16_t(0u - index),[&]{ return check(ctx, why); }};
    Bytes tmp;
    if (!io.acquire() || !io.read_all(tmp) || !check(ctx, why) || !io.verify(tmp) ||
        !io.release() || !check(ctx, why)) return false;
    saved = tmp;
    data.swap(tmp);
    return true;
}

bool SiiSession::program(ecx_contextt& ctx, std::size_t index, const Bytes& data, std::string& why) {
    if (index >= count() || !check(ctx, why)) return false;
    auto& target = stations_[index];
    if (target.attempted || !candidate_ok(data, target.saved) || data == target.saved) {
        why = "require original verified backup and changed valid Lustage SII";
        return false;
    }
    Access io{ctx,why,uint16_t(0u - index),[&]{ return check(ctx, why); }};
    if (!io.acquire() || !io.verify(target.saved) || !check(ctx, why)) return false;
    target.attempted = true;
    // 先写类别、邮箱，最后写设备身份。只写差异字，同会话中不重试写入。
    // EEPROM 操作不具备掉电原子性。写入中断后必须重新读回并检查。
    for (std::size_t end = size_bytes; end > 16; end -= 2) {
        const auto off = end - 2;
        if (u16(data,off) == u16(target.saved,off)) continue;
        if (!io.put_word(off, u16(data,off))) {
            why += " at byte " + std::to_string(off) + ", image may be incomplete";
            return false;
        }
    }
    return io.verify(data) && check(ctx, why) && io.verify(data) &&
           io.release() && check(ctx, why);
}
} // namespace lustage
