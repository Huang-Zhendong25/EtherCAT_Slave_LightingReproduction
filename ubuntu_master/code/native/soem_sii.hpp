#pragma once
#include <soem/soem.h>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace lustage {
// 在 SOEM 全链初始化之前核验 SII，成功返回站数，失败返回 0。
// 只临时借用 EEPROM 接口，不写 EEPROM，不改变 AL 状态。
int preflight_control(ecx_contextt& ctx, std::string& why);

// 维护全程不调用 ecx_config_init 或 ecx_detect_slaves。两者均会广播重置 AL。
// index 为物理站序减一，独立于光源的 LampID、别名和 MCU UID。
class SiiSession {
public:
    bool scan(ecx_contextt& ctx, std::string& why);
    std::size_t count() const { return stations_.size(); }
    bool backup(ecx_contextt& ctx, std::size_t index, std::vector<uint8_t>& data, std::string& why);
    bool program(ecx_contextt& ctx, std::size_t index, const std::vector<uint8_t>& data, std::string& why);
private:
    struct Station {
        std::array<uint16_t,7> identity{};
        std::vector<uint8_t> saved;
        bool attempted = false;
    };
    std::vector<Station> stations_;
    bool changed_ = false;
    bool check(ecx_contextt& ctx, std::string& why, bool initial = false);
};
} // namespace lustage
