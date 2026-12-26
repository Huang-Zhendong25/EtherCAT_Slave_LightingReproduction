#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lustage {

// UID 按 0x2006:01..03 的顺序，每个 U32 写成 8 位大写十六进制。
struct Device {
    std::string uid;
    uint16_t lamp = 0;
    bool display = true;
    uint8_t led = 0;
    uint16_t period = 500;
    bool fan = false;
    uint8_t mode = 0;
    std::array<uint16_t, 6> ma{};
    int temp = 0; // 0.1 °C
    bool temp_valid = false;
    uint16_t fault = 0;
    uint16_t dac_version = 0, dac_detail = 0;
    uint32_t dac_error = 0;
    std::array<uint32_t,4> counters{};
    uint32_t calibration = 0;
};

// 按从站视角命名。Rx/RxPDO 是主站发给从站的 16 字节。
struct Rx { uint16_t control, target, duty[6]; };
struct Tx { uint16_t status, applied; };
static_assert(sizeof(Rx) == 16 && sizeof(Tx) == 4, "light PDO size mismatch");

// 同一时刻仅允许一个线程使用 bus。外部索引从 0 开始，内部 SOEM 从 1 开始。
// 周期内仅 exchange 使用底层网口。SDO 与 SII 操作只在停机后执行。
class SoemBus {
public:
    SoemBus();
    ~SoemBus();
    SoemBus(const SoemBus&) = delete;
    SoemBus& operator=(const SoemBus&) = delete;

    bool open(const std::string& nic, std::vector<Device>& devices, bool maintenance = false);
    bool refresh(std::size_t index, Device& device);
    bool configure(std::size_t index, const Device& value);
    bool start();
    bool verify_preop();
    int exchange(const Rx* outputs, Tx* inputs, int64_t& dc_ns);
    int expected() const;
    void stop();
    void close();
    const std::string& error() const;
    bool read_sii(std::size_t index, std::vector<uint8_t>& data);
    bool write_sii(std::size_t index, const std::vector<uint8_t>& data);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace lustage
