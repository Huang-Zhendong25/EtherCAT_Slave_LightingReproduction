// Ubuntu 原生 EtherCAT 主站。普通会话与按站 EEPROM 维护互斥。
// 仅在 PRE-OP 做阻塞 SDO，周期线程是 SOEM 上下文的唯一所有者。
#include "soem_bus.hpp"
#include <soem/soem.h>
#include "soem_sii.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <set>
#include <thread>
#ifdef __linux__
#include <net/if.h>
#include <sys/socket.h>
#include <unistd.h>
#include <sys/ioctl.h>
#endif

namespace lustage {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr uint32_t period_ns = 4000000;
constexpr int sdo_timeout = 100000; // us，写电流含两片 DAC 读回与稳定等待
static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "SOEM adapter needs little endian");

std::string hexword(uint32_t word) {
    char buf[9]{};
    std::snprintf(buf, sizeof(buf), "%08X", static_cast<unsigned>(word));
    return buf;
}

void advance(Clock::time_point& next) {
    next += 4ms;
    const auto now = Clock::now();
    if (next < now) next += (1 + (now - next) / 4ms) * 4ms;
    std::this_thread::sleep_until(next);
}
} // namespace

struct SoemBus::Impl {
    ecx_contextt ctx{};
    // SOEM map API 不带上限。先核对固定 PDO，再分配全站最大 21 字节
    // (16+4 和可选的 mailbox status)，额外空间供 SOEM 映射。
    std::array<uint8_t, 65536> image{};
    std::vector<std::string> ids;
    std::string why;
    std::string nic;
    bool socket_open = false, maintenance = false;
    bool mapped = false, cyclic = false, running = false, reconnect = false;
    bool clear_promisc = false;
    int goal = 0, timeout_us = 0, dc_enabled = 0;
    SiiSession sii;

    ~Impl() {
        if (socket_open) {
#ifdef __linux__
            // SOEM Linux 2.x 通过 ioctl 设置 IFF_PROMISC，关闭文件描述符
            // 不保证复原。仅清理由本次 open 新设置的那一位。
            if (clear_promisc && ctx.port.sockhandle >= 0) {
                ifreq f{};
                std::memcpy(f.ifr_name, nic.data(), nic.size());
                if (ioctl(ctx.port.sockhandle, SIOCGIFFLAGS, &f) == 0) {
                    f.ifr_flags &= ~IFF_PROMISC;
                    (void)ioctl(ctx.port.sockhandle, SIOCSIFFLAGS, &f);
                }
            }
#endif
            ecx_close(&ctx);
        }
    }

    bool fail(const std::string& msg) { why = msg; return false; }
    bool station(int n, const std::string& msg) {
        return fail("slave " + std::to_string(n) + ": " + msg);
    }
    bool preop(std::size_t i) {
        if (!socket_open || maintenance || cyclic || reconnect || i >= ids.size())
            return fail("require a connected PRE-OP light");
        uint16_t state = 0;
        return (read_reg(i+1, ECT_REG_ALSTAT, state) && state == EC_STATE_PRE_OP)
            || station(i+1, "not in PRE-OP");
    }

    template<class T> bool read_reg(int n, uint16_t address, T& v) {
        return ecx_FPRD(&ctx.port, ctx.slavelist[n].configadr, address,
                        sizeof(v), &v, EC_TIMEOUTRET) == 1;
    }
    bool write_reg(int n, uint16_t address, uint16_t value) {
        uint16_t actual = 0;
        return ecx_FPWR(&ctx.port, ctx.slavelist[n].configadr, address,
                        sizeof(value), &value, EC_TIMEOUTRET) == 1 &&
               read_reg(n, address, actual) && actual == value;
    }

    bool od_error(int n, uint16_t index, int sub, const char* action) {
        char msg[80]{};
        std::snprintf(msg, sizeof(msg), "%s 0x%04X:%02X", action, index, sub);
        std::string reason(msg);
        ec_errort e{};
        while (ecx_poperror(&ctx, &e)) {
            if (e.Etype == EC_ERR_TYPE_SDO_ERROR && e.Slave == n &&
                e.Index == index && e.SubIdx == sub) {
                reason = std::string(msg) + " (abort 0x" + hexword(uint32_t(e.AbortCode)) + ")";
            }
        }
        return station(n, reason);
    }
    template<class T> bool get(int n, uint16_t index, uint8_t sub, T& value) {
        int size = sizeof(T);
        return (ecx_SDOread(&ctx, n, index, sub, FALSE, &size, &value, sdo_timeout) > 0 &&
                size == static_cast<int>(sizeof(T))) || od_error(n, index, sub, "SDO read");
    }
    template<class T> bool check(int n, uint16_t index, uint8_t sub, T expected) {
        T actual{};
        return get(n, index, sub, actual) &&
               (actual == expected || od_error(n, index, sub, "unexpected value"));
    }
    template<class T> bool put(int n, uint16_t index, uint8_t sub, T value, bool verify = true) {
        if (ecx_SDOwrite(&ctx, n, index, sub, FALSE, sizeof(T), &value, sdo_timeout) <= 0)
            return od_error(n, index, sub, "SDO write");
        return !verify || check(n, index, sub, value);
    }

    bool identity(int n) {
        const auto& s = ctx.slavelist[n];
        if (s.eep_man != 0xfffffffeu || s.eep_id != 0x4c495447u || s.eep_rev != 0x00020000u)
            return station(n, "SII identity mismatch, inspect EEPROM in maintenance");
        if (!s.hasdc || !(s.mbx_proto & 4) || s.mbx_l != 128 || s.mbx_rl != 128 ||
            s.mbx_wo != 0x1000 || s.mbx_ro != 0x1080)
            return station(n, "require DC and Lustage CoE mailboxes");
        if (!check(n, 0x1018, 1, s.eep_man) || !check(n, 0x1018, 2, s.eep_id) ||
            !check(n, 0x1018, 3, s.eep_rev) || !check(n, 0x2000, 1, uint16_t(0x0200)) ||
            !check(n, 0x2000, 2, uint16_t(0x0023))) return false;
        // SOEM 根据 0x1C00 解释方向。仅核对 PDO 条目无法发现 SM2/3 反向。
        std::array<uint8_t,5> types{};
        for (unsigned j=0; j<types.size(); ++j)
            if (!get(n, 0x1c00, j, types[j])) return false;
        if (types != std::array<uint8_t,5>{4,1,2,3,4}) {
            char msg[160];
            std::snprintf(msg, sizeof(msg), "0x1C00 count=%u SM0..3=%u,%u,%u,%u (expected 1,2,3,4), check F407 SSC",
                          types[0], types[1], types[2], types[3], types[4]);
            return station(n,msg);
        }
        // 不能只检查 PDO 总长。相同长度的字段移位也会造成错误调光。
        for (int dir = 0; dir < 2; ++dir) {
            const uint16_t assignment = 0x1c12 + dir;
            const uint16_t mapping = dir ? 0x1a00 : 0x1600;
            const uint8_t count = dir ? 2 : 8;
            if (!check(n, assignment, 0, uint8_t(1)) || !check(n, assignment, 1, mapping) ||
                !check(n, mapping, 0, count)) return false;
            for (int sub = 1; sub <= count; ++sub) {
                uint32_t field = (dir ? 0x60000010u : 0x70000010u) + (sub << 8);
                if (!check(n, mapping, sub, field)) return false;
            }
        }
        return true;
    }

    bool uid(int n, std::string& id) {
        id.clear();
        for (uint8_t sub = 1; sub <= 3; ++sub) {
            uint32_t word{};
            if (!get(n, 0x2006, sub, word)) return false;
            id += hexword(word);
        }
        return (id != std::string(24,'0') && id != std::string(24,'F')) ||
               station(n, "invalid board UID");
    }
    bool read_device(int n, Device& out) {
        Device d;
        int16_t temp{};
        uint8_t valid{}, display{}, fan{};
        if (!uid(n, d.uid) || !get(n, 0x2000, 3, d.calibration) ||
            !get(n, 0x2001, 1, d.lamp) || !get(n, 0x2002, 1, temp) ||
            !get(n, 0x2002, 2, valid) || !get(n, 0x2002, 3, d.fault) ||
            !get(n, 0x2004, 1, display) || !get(n, 0x2004, 2, d.led) ||
            !get(n, 0x2004, 3, d.period) || !get(n, 0x2004, 4, fan) ||
            !get(n, 0x2005, 1, d.mode)) return false;
        d.temp = temp;
        d.temp_valid = valid == 1;
        d.display = display != 0;
        d.fan = fan != 0;
        for(int j=0;j<4;++j)
            if(!get(n,0x2002,4+j,d.counters[j]))return false;
        // 暂存区可能只写了一半。未提交时仅报告禁用，不能沿用旧的 0x2003。
        uint8_t configured{};
        if (!get(n, 0x2005, 9, configured) || !get(n, 0x2002, 8, d.dac_version)) return false;
        if (d.dac_version == 1 &&
            (!get(n, 0x2007, 1, d.dac_error) || !get(n, 0x2007, 2, d.dac_detail))) return false;
        if (configured > 1) return station(n, "invalid Configured flag");
        if (configured) {
            for (int j = 0; j < 6; ++j)
                if (!get(n, 0x2003, 1+j, d.ma[j]) ||
                    !check(n, 0x2005, 2+j, d.ma[j])) return false;
        }
        out = d;
        return true;
    }
    // BRD 的 AL 状态是全部站状态按位或。仅判定单个状态位的精确匹配，
    // 并要求 WKC 等于站数。SM 映射和启动时的 SDO 遍历放在禁光阶段。
    bool command(uint16_t state) {
        ctx.slavelist[0].state = state;
        return ecx_writestate(&ctx, 0) == ctx.slavecount;
    }
    bool all_in(uint16_t state) {
        uint16_t actual{};
        return ecx_BRD(&ctx.port, 0, ECT_REG_ALSTAT, sizeof(actual),
                       &actual, 600) == ctx.slavecount && actual == state;
    }
    bool wait_state(uint16_t state) {
        const auto limit = Clock::now() + 2s;
        do {
            // BRD 确认实际 AL 状态和 WKC，但不会刷新 SOEM 的单站状态。
            // SOEM 2.x 的邮箱发送依赖该缓存，首次 SDO 前必须同步。
            if (all_in(state) && ecx_readstate(&ctx) == state) {
                bool ready = true;
                for (int n = 1; n <= ctx.slavecount; ++n) {
                    if (ctx.slavelist[n].state != state) {
                        ready = false;
                        break;
                    }
                }
                if (ready) return true;
            }
            std::this_thread::sleep_for(2ms);
        } while (Clock::now() < limit);
        return false;
    }
    bool report_state(const char* stage, uint16_t expected = 0) {
        ecx_readstate(&ctx);
        for (int n = 1; n <= ctx.slavecount; ++n) {
            const auto& s = ctx.slavelist[n];
            if (s.ALstatuscode || (s.state & EC_STATE_ERROR))
                return station(n, std::string(stage) + " AL 0x" + hexword(s.ALstatuscode).substr(4));
        }
        // PDI 失联时 ESC 可以一直停在 INIT，AL 状态码仍为 0。
        // 只读错误计数，保留现场。旧错误可能跨会话累积，不能据此判死。
        if (expected) {
            for (int n = 1; n <= ctx.slavecount; ++n) {
                uint16_t al{};
                if (!read_reg(n, ECT_REG_ALSTAT, al))
                    return station(n, std::string(stage) + ", AL status unreadable, check link");
                if (al == expected) continue;
                std::string msg = std::string(stage) + ", AL state 0x" + hexword(al).substr(4);
                uint8_t errors{};
                if (read_reg(n, 0x030d, errors))
                    msg += ", PDI errors=" + std::to_string(errors);
                return station(n, msg + ", check F407 and SPI wiring");
            }
        }
        return fail(stage);
    }

    void disable_dc() {
        while (dc_enabled > 0) {
            ecx_dcsync0(&ctx, dc_enabled, FALSE, 0, 0);
            --dc_enabled;
        }
    }

    bool setup() {
        // 默认 config_map 会直接请求 SAFE-OP。手动控制转换，先完成
        // 全部 SM、看门狗和 DC 寄存器设置，防止 SSC 拒绝 SAFE-OP。
        ctx.manualstatechange = 1;
        if (!mapped) {
            const int bytes = ecx_config_map_group(&ctx, image.data(), 0);
            auto& group = ctx.grouplist[0];
            if (bytes <= 0 || std::size_t(bytes) > image.size() ||
                group.nsegments == 0 || group.nsegments >= EC_MAXBUF || group.blockLRW)
                return fail("invalid SOEM process data mapping");
            for (int n = 1; n <= ctx.slavecount; ++n) {
                const auto& s = ctx.slavelist[n];
                if (!s.inputs || !s.outputs || s.Obytes != sizeof(Rx) ||
                    s.Ibytes != sizeof(Tx) || s.Istartbit || s.Ostartbit ||
                    s.SM[2].StartAddr != 0x1100 || s.SM[3].StartAddr != 0x1400 ||
                    s.SM[2].SMlength != 16 || s.SM[3].SMlength != 4 ||
                    s.SMtype[2] != 3 || s.SMtype[3] != 4 ||
                    (s.SM[2].SMflags & 0xff) != 0x64 || (s.SM[3].SMflags & 0xff) != 0x20) {
                    char msg[192];
                    std::snprintf(msg,sizeof(msg),
                        "Rx/Tx %u/%u B (need 16/4), SM2 type %u @%04X %u B ctrl %02X, SM3 type %u @%04X %u B ctrl %02X",
                        s.Obytes,s.Ibytes,s.SMtype[2],s.SM[2].StartAddr,s.SM[2].SMlength,s.SM[2].SMflags&255,
                        s.SMtype[3],s.SM[3].StartAddr,s.SM[3].SMlength,s.SM[3].SMflags&255);
                    return station(n,msg);
                }
            }
            goal = 2 * group.outputsWKC + group.inputsWKC;
            if (goal <= 0) return fail("zero expected WKC");
            // receive_processdata 的超时逐段生效，不能给每段 2 ms。
            timeout_us = 1800 / group.nsegments;
            mapped = true;
        }
        if (!ecx_configdc(&ctx) || !ctx.grouplist[0].hasdc)
            return fail("DC reference unavailable");
        for (int n = 1; n <= ctx.slavecount; ++n) {
            // ET1100 40 ns × (2498 + 2) × 100 = 10 ms 过程数据看门狗。
            if (!write_reg(n, 0x0400, 2498) || !write_reg(n, 0x0420, 100))
                return station(n, "SM watchdog readback mismatch");
            ecx_dcsync0(&ctx, n, TRUE, period_ns, 0);
            dc_enabled = n;
            uint8_t active{};
            uint32_t cycle{};
            if (!read_reg(n, ECT_REG_DCSYNCACT, active) || (active & 7u) != 3 ||
                !read_reg(n, ECT_REG_DCCYCLE0, cycle) || cycle != period_ns)
                return station(n, "SYNC0 readback mismatch");
        }
        return true;
    }

    int transfer(const Rx* commands, Tx* inputs, int64_t& dc) {
        dc = 0;
        for (int i = 0; i < ctx.slavecount; ++i) {
            auto* dst = ctx.slavelist[i+1].outputs;
            if (commands) std::memcpy(dst, commands + i, sizeof(Rx));
            else std::memset(dst, 0, sizeof(Rx));
        }
        // 清除旧 DC 结果。回包不完整时不给上层提供上一周期的反馈。
        ctx.DCtime = 0;
        if (ecx_send_processdata(&ctx) <= 0) return EC_NOFRAME;
        const int wkc = ecx_receive_processdata(&ctx, timeout_us);
        if (wkc != goal || ctx.DCtime <= 0) return wkc == goal ? EC_NOFRAME : wkc;
        dc = ctx.DCtime;
        if (inputs)
            for (int i = 0; i < ctx.slavecount; ++i)
                std::memcpy(inputs + i, ctx.slavelist[i+1].inputs, sizeof(Tx));
        return wkc;
    }
    bool dark(bool require_sync) {
        int64_t dc{};
        if (transfer(nullptr, nullptr, dc) != goal) return false;
        for (int n = 1; n <= ctx.slavecount; ++n) {
            Tx tx{};
            std::memcpy(&tx, ctx.slavelist[n].inputs, sizeof(tx));
            if ((tx.status & 0x0c) || (require_sync && !(tx.status & 2))) return false;
        }
        return true;
    }
    bool to_op() {
        if (!command(EC_STATE_SAFE_OP)) return fail("SAFE-OP request failed");
        const auto limit = Clock::now() + 4s;
        auto next = Clock::now();
        bool requested = false;
        unsigned stable = 0;
        // ecx_dcsync0 约 100ms 后才开始输出。SSC 自身检查约 200ms PLL。
        // 过渡期间不能调用阻塞式 ecx_statecheck 等待所有从站。
        do {
            const bool valid = dark(true);
            const auto target = requested ? EC_STATE_OPERATIONAL : EC_STATE_SAFE_OP;
            if (valid && all_in(target)) ++stable;
            else stable = 0;
            if (stable >= 3) {
                if (requested) return true;
                if (!command(EC_STATE_OPERATIONAL)) return fail("OP request failed");
                requested = true;
                stable = 0;
            }
            advance(next);
        } while (Clock::now() < limit);
        return report_state(requested ? "OP sync timeout" : "SAFE-OP sync timeout");
    }
};

SoemBus::SoemBus() : impl_(std::make_unique<Impl>()) {}
SoemBus::~SoemBus() { stop(); }

bool SoemBus::open(const std::string& nic, std::vector<Device>& devices, bool maintenance) {
    close();
    devices.clear();
    auto& p = *impl_;
    auto& c = p.ctx;
    if (nic.empty() || nic.size() >= 16 || nic.find('\0') != std::string::npos)
        return p.fail("invalid interface name");
    p.nic = nic;
#ifdef __linux__
    if (!if_nametoindex(nic.c_str())) return p.fail("interface not found");
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return p.fail("cannot inspect interface");
    ifreq f{};
    std::memcpy(f.ifr_name, nic.data(), nic.size());
    const bool ok = ioctl(fd, SIOCGIFFLAGS, &f) == 0;
    ::close(fd);
    if (!ok || !(f.ifr_flags & IFF_UP) || !(f.ifr_flags & IFF_RUNNING) ||
        (f.ifr_flags & IFF_LOOPBACK))
        return p.fail("EtherCAT interface must be up with carrier");
    p.clear_promisc = !(f.ifr_flags & IFF_PROMISC);
#endif
    // 失败路径同样释放 ecx_init 已分配的邮箱锁、网口及其标志。
    const auto cleanup = [&]() {
        auto why = p.why;
        close();
        return impl_->fail(why);
    };
    p.socket_open = true;
    if (ecx_init(&c, nic.c_str()) <= 0) {
        p.fail("SOEM raw socket/init failed, verify NIC and capabilities");
        return cleanup();
    }
    if (maintenance) {
        // 仅读取整链 ESC 状态，不解析未知 SII、不配置邮箱、不进入 OP。
        if (!p.sii.scan(c, p.why)) return cleanup();
        p.maintenance = true;
        devices.resize(p.sii.count());
        return true;
    }

    // ecx_config_init 会重置整条链。先排除混入原厂 SII 的站，保留已绑定灯号。
    const int count = preflight_control(c, p.why);
    if (!count) return cleanup();
    if (ecx_config_init(&c) != count || c.slavecount != count ||
        !p.wait_state(EC_STATE_PRE_OP)) {
        p.report_state("PRE-OP scan failed", EC_STATE_PRE_OP);
        return cleanup();
    }
    std::vector<Device> temp(count);
    std::set<std::string> seen;
    for (int n = 1; n <= count; ++n) {
        auto& d = temp[n-1];
        if (!p.identity(n) || !p.read_device(n, d)) return cleanup();
        if (!seen.insert(d.uid).second) {
            p.station(n, "duplicate UID");
            return cleanup();
        }
        p.ids.push_back(d.uid);
    }
    devices.swap(temp);
    return true;
}

bool SoemBus::refresh(std::size_t index, Device& d) {
    auto& p = *impl_;
    p.why.clear();
    Device actual;
    if (!p.preop(index) || !p.read_device(index+1, actual)) return false;
    if (actual.uid != p.ids[index]) return p.station(index+1, "UID changed");
    d = actual;
    return true;
}

bool SoemBus::configure(std::size_t index, const Device& d) {
    auto& p = *impl_;
    p.why.clear();
    if (!p.preop(index)) return false;
    const int n = static_cast<int>(index) + 1;
    std::string uid;
    if (!p.uid(n, uid)) return false;
    if (uid != p.ids[index] || uid != d.uid) return p.station(n, "UID mismatch");
    if (d.lamp > 776 || d.mode > 1 || d.led > 2 || d.period < 2)
        return p.station(n, "bad light configuration");
    bool current = false;
    for (int j = 0; j < 6; ++j) {
        if (!d.ma[j]) continue;
        current = true;
        if ((!d.mode && j >= 3) || d.ma[j] < (j < 3 ? 100 : 110) || d.ma[j] > 1400)
            return p.station(n, "invalid current or disabled color");
    }
    if (!p.put(n, 0x2001, 1, d.lamp) || !p.put(n, 0x2004, 1, uint8_t(d.display)) ||
        !p.put(n, 0x2004, 2, d.led) || !p.put(n, 0x2004, 3, d.period) ||
        !p.put(n, 0x2004, 4, uint8_t(d.fan)) || !p.put(n, 0x2005, 1, d.mode)) return false;
    for (int j = 0; j < 6; ++j)
        if (!p.put(n, 0x2005, 2+j, d.ma[j])) return false;
    if (!d.lamp || !current) return p.check(n, 0x2005, 9, uint8_t(0));
    // Commit 是命令，读回始终为 0。以 Configured 和六路已应用值确认提交。
    if (!p.put(n, 0x2005, 8, uint16_t(1), false) ||
        !p.check(n, 0x2005, 9, uint8_t(1))) return false;
    for (int j = 0; j < 6; ++j)
        if (!p.check(n, 0x2003, 1+j, d.ma[j])) return false;
    return true;
}

bool SoemBus::start() {
    auto& p = *impl_;
    p.why.clear();
    if (!p.preop(0) || !p.all_in(EC_STATE_PRE_OP)) return p.fail("PRE-OP required");
    for (std::size_t i = 0; i < p.ids.size(); ++i) {
        std::string uid;
        if (!p.uid(i+1, uid)) return false;
        if (uid != p.ids[i]) return p.station(i+1, "UID changed before start");
    }
    if (!p.setup()) {
        p.disable_dc();
        p.reconnect = true;
        p.why += "，需重新连接";
        return false;
    }
    p.cyclic = true;
    if (!p.to_op()) {
        stop();
        return false;
    }
    p.running = true;
    return true;
}

int SoemBus::exchange(const Rx* outputs, Tx* inputs, int64_t& dc_ns) {
    dc_ns = 0;
    if (!impl_->running || !outputs || !inputs) return EC_NOFRAME;
    return impl_->transfer(outputs, inputs, dc_ns);
}

int SoemBus::expected() const { return impl_->goal; }
bool SoemBus::verify_preop() {
    auto& p = *impl_;
    return p.socket_open && !p.cyclic && p.all_in(EC_STATE_PRE_OP);
}
const std::string& SoemBus::error() const { return impl_->why; }

void SoemBus::stop() {
    auto& p = *impl_;
    if (!p.cyclic) return;
    p.running = false;
    auto next = Clock::now();
    unsigned off = 0;
    for (unsigned i = 0; i < 8 && off < 3; ++i) {
        off = p.dark(false) ? off + 1 : 0;
        advance(next);
    }
    // 若链路已经中断，不能报告“已禁光”。要求重新扫描。
    const bool safe = p.command(EC_STATE_SAFE_OP) && p.wait_state(EC_STATE_SAFE_OP);
    const bool pre = p.command(EC_STATE_PRE_OP) && p.wait_state(EC_STATE_PRE_OP);
    p.disable_dc();
    p.cyclic = false;
    if (off < 3 || !safe || !pre) {
        p.reconnect = true;
        if (p.why.empty()) p.fail("disable or PRE-OP unconfirmed, rescan");
    }
}

void SoemBus::close() {
    stop();
    impl_ = std::make_unique<Impl>();
}

bool SoemBus::read_sii(std::size_t index, std::vector<uint8_t>& data) {
    auto& p = *impl_;
    p.why.clear();
    data.clear();
    if (!p.maintenance || index >= p.sii.count()) return p.fail("select a valid maintenance station");
    return p.sii.backup(p.ctx, index, data, p.why);
}

bool SoemBus::write_sii(std::size_t index, const std::vector<uint8_t>& data) {
    auto& p = *impl_;
    p.why.clear();
    if (!p.maintenance || index >= p.sii.count()) return p.fail("select a valid maintenance station");
    return p.sii.program(p.ctx, index, data, p.why);
}
} // namespace lustage
