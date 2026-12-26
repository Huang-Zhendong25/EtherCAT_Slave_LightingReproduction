/* 光源板辅助服务。温度和显示分步处理，不忙等外设，也不屏蔽同步中断。 */
#include "light_aux.h"
#include "main.h"

#define CONVERT_WAIT_MS  760U
#define SAMPLE_MAX_MS   2500U
#define RETRY_MS         231U

static uint32_t cycles_per_us;

static bool elapsed_us(uint32_t from, uint32_t us)
{
    return (uint32_t)(DWT->CYCCNT - from) >= cycles_per_us * us;
}

/* PE3 开漏并带板上上拉，假定总线上只有一颗外部供电的 DS18B20。
 * TIM7 单次中断只推进一个时序步骤。若高优先级中断导致错过采样窗口，
 * 放弃本次读数，稍后由主循环重试。 */
enum WireState {
    W_IDLE, W_RESET_RELEASE, W_PRESENCE, W_SLOT, W_TX_RELEASE,
    W_RX_RELEASE, W_RX_SAMPLE, W_FAILED, W_CONVERTING, W_READ_RESET, W_COMPLETE
};

static volatile enum WireState wire;
static volatile uint8_t scratch[9];
static volatile uint8_t bit_index;
static volatile bool reading;
static volatile uint32_t edge_cycles;
static volatile uint32_t wire_ms;
static uint32_t sample_ms;
static int16_t sample;
static bool valid;

static void dq(bool high)
{
    TEMP_DQ_GPIO_Port->BSRR = high ? TEMP_DQ_Pin : ((uint32_t)TEMP_DQ_Pin << 16);
}

static bool dq_high(void)
{
    return (TEMP_DQ_GPIO_Port->IDR & TEMP_DQ_Pin) != 0U;
}

/* TIM7 在单脉冲结束时自动停表。ARR 未启用预装载，下一段延时从零开始。 */
static void after_us(enum WireState next, uint16_t us)
{
    wire = next;
    TIM7->ARR = us - 1U;
    TIM7->CNT = 0U;
    TIM7->CR1 = TIM_CR1_OPM | TIM_CR1_CEN;
}

static void reset_sensor(bool read)
{
    reading = read;
    bit_index = 0U;
    if (!dq_high()) {
        wire = W_FAILED;
        return;
    }
    dq(false);
    after_us(W_RESET_RELEASE, 510U);
}

static bool transmit_one(void)
{
    /* 单器件可用 Skip ROM (0xCC)，随后按低位优先发送读暂存器或启动转换命令。 */
    unsigned command = bit_index < 8U ? 0xCCU : (reading ? 0xBEU : 0x44U);
    return (command & (1U << (bit_index & 7U))) != 0U;
}

void LightAux_TimerIRQ(void)
{
    bool high;
    uint8_t index;
    uint8_t mask;

    if ((TIM7->SR & TIM_SR_UIF) == 0U) {
        return;
    }
    TIM7->SR = 0U;
    switch (wire) {
    case W_RESET_RELEASE:
        dq(true);
        after_us(W_PRESENCE, 65U);
        break;
    case W_PRESENCE:
        if (dq_high()) {
            wire = W_FAILED;
        } else {
            /* 释放复位到首个时隙共等待 65 + 425 µs，满足至少 480 µs 的恢复时间。 */
            after_us(W_SLOT, 425U);
        }
        break;
    case W_SLOT:
        if (!dq_high()) {
            wire = W_FAILED;
            break;
        }
        /* 前 16 位为命令。读数还需 9 个字节，启动转换则只先取 1 个忙标志。 */
        if (bit_index == (reading ? 88U : 17U)) {
            wire_ms = HAL_GetTick();
            wire = reading ? W_COMPLETE : W_CONVERTING;
            break;
        }
        edge_cycles = DWT->CYCCNT;
        dq(false);
        if (bit_index < 16U) {
            after_us(W_TX_RELEASE, transmit_one() ? 4U : 64U);
        } else {
            after_us(W_RX_RELEASE, 2U);
        }
        break;
    case W_TX_RELEASE:
        dq(true);
        high = transmit_one();
        if (elapsed_us(edge_cycles, high ? 15U : 120U)) {
            wire = W_FAILED;
            break;
        }
        ++bit_index;
        after_us(W_SLOT, high ? 65U : 6U);
        break;
    case W_RX_RELEASE:
        dq(true);
        after_us(W_RX_SAMPLE, 8U);
        break;
    case W_RX_SAMPLE:
        high = dq_high();
        if (elapsed_us(edge_cycles, 15U)) {
            wire = W_FAILED;
            break;
        }
        /* 上电默认值也可能通过 CRC。要求启动后先读到忙（位 16 为低），
         * 主循环等待 760 ms 后再读到就绪（位 17 为高），才开始读取暂存器。 */
        if (!reading && bit_index == 17U) {
            if (high) {
                after_us(W_READ_RESET, 60U);
            } else {
                wire = W_FAILED;
            }
            break;
        }
        if (!reading && high) {
            wire = W_FAILED;
            break;
        }
        if (reading) {
            index = (uint8_t)((bit_index - 16U) >> 3);
            mask = (uint8_t)(1U << (bit_index & 7U));
            if (high) {
                scratch[index] |= mask;
            } else {
                scratch[index] &= (uint8_t)~mask;
            }
        }
        ++bit_index;
        after_us(W_SLOT, 60U);
        break;
    case W_READ_RESET:
        reset_sensor(true);
        break;
    default:
        /* 转换等待、完成或失败后停表，交给主循环处理。 */
        break;
    }
}

static bool decode_temperature(void)
{
    uint8_t crc = 0U;
    unsigned i;
    unsigned j;
    int32_t raw;
    unsigned resolution;

    for (i = 0U; i < 8U; ++i) {
        crc ^= scratch[i];
        for (j = 0U; j < 8U; ++j) {
            crc = (uint8_t)((crc >> 1) ^ ((crc & 1U) ? 0x8CU : 0U));
        }
    }
    /* 总线持续拉低时全零数据也能通过 CRC，故同时检查配置寄存器的固定位。 */
    if (crc != scratch[8] || (scratch[4] & 0x9FU) != 0x1FU) {
        return false;
    }
    /* 按 9～12 位分辨率屏蔽未定义低位，再把有符号的 1/16 °C 四舍五入到 0.1 °C。 */
    resolution = (scratch[4] >> 5) & 3U;
    raw = (int32_t)scratch[0] | ((int32_t)scratch[1] << 8);
    raw &= ~((1L << (3U - resolution)) - 1L);
    if (raw >= 32768L) {
        raw -= 65536L;
    }
    if (raw < -55 * 16 || raw > 125 * 16) {
        return false;
    }
    sample = (int16_t)((raw * 10 + (raw < 0 ? -8 : 8)) / 16);
    return true;
}

static void poll_sensor(uint32_t now)
{
    switch (wire) {
    case W_IDLE:
        if ((uint32_t)(now - wire_ms) >= RETRY_MS) {
            wire_ms = now;
            reset_sensor(false);
        }
        break;
    case W_CONVERTING:
        if ((uint32_t)(HAL_GetTick() - wire_ms) >= CONVERT_WAIT_MS) {
            edge_cycles = DWT->CYCCNT;
            dq(false);
            after_us(W_RX_RELEASE, 2U);
        }
        break;
    case W_COMPLETE:
        valid = decode_temperature();
        sample_ms = wire_ms;
        wire_ms = now;
        wire = W_IDLE;
        break;
    case W_FAILED:
        valid = false;
        wire_ms = now;
        wire = W_IDLE;
        break;
    default:
        break;
    }
}

bool LightAux_Temperature(int16_t *deci_c)
{
    if (!valid || deci_c == NULL || (uint32_t)(HAL_GetTick() - sample_ms) >= SAMPLE_MAX_MS) {
        return false;
    }
    *deci_c = sample;
    return true;
}

/* TM1650 每轮 Poll 最多推进一个总线阶段。下方地址已包含写方向位。
 * SDA、SCL 均为开漏，第 9 个时钟释放 SDA，读取器件的 ACK。 */
enum DisplayState {
    DISP_IDLE, DISP_START, DISP_SETUP, DISP_CLOCK, DISP_FALL,
    DISP_STOP_LOW, DISP_STOP_CLOCK, DISP_STOP_RELEASE
};

static struct {
    enum DisplayState state;
    uint32_t edge;
    uint32_t last_try;
    uint16_t requested_id;
    bool requested_on;
    bool dirty;
    bool retry;
    bool nack;
    uint8_t reg;
    uint8_t bit;
    uint8_t bytes[2];
} display_bus;

static void sda(bool high)
{
    DISPLAY_SDA_GPIO_Port->BSRR = high ? DISPLAY_SDA_Pin : ((uint32_t)DISPLAY_SDA_Pin << 16);
}

static void scl(bool high)
{
    DISPLAY_SCL_GPIO_Port->BSRR = high ? DISPLAY_SCL_Pin : ((uint32_t)DISPLAY_SCL_Pin << 16);
}

static void prepare_register(void)
{
    static const uint8_t segments[10] = {
        0x3FU, 0x06U, 0x5BU, 0x4FU, 0x66U,
        0x6DU, 0x7DU, 0x07U, 0x7FU, 0x6FU
    };
    static const uint16_t divisor[4] = {1000U, 100U, 10U, 1U};
    uint8_t reg = display_bus.reg;

    if (reg < 4U) {
        display_bus.bytes[0] = (uint8_t)(0x68U + 2U * reg);
        display_bus.bytes[1] = segments[(display_bus.requested_id / divisor[reg]) % 10U];
    } else {
        display_bus.bytes[0] = 0x48U;
        display_bus.bytes[1] = display_bus.requested_on ? 0x09U : 0x00U;
    }
    display_bus.bit = 0U;
    display_bus.nack = false;
    sda(false);
    display_bus.state = DISP_START;
}

static void poll_display(uint32_t now)
{
    uint8_t index;
    if (!elapsed_us(display_bus.edge, 5U)) {
        return;
    }
    switch (display_bus.state) {
    case DISP_IDLE:
        if (display_bus.retry && (uint32_t)(now - display_bus.last_try) < RETRY_MS) {
            return;
        }
        /* 改号或 NACK 重试时从第一位重新发送，避免只刷新部分数字。
         * 关闭显示时直接写控制寄存器，保留应用层的灯号。 */
        if (display_bus.dirty || display_bus.retry) {
            display_bus.reg = display_bus.requested_on ? 0U : 4U;
            display_bus.dirty = false;
            display_bus.retry = false;
        } else if (display_bus.reg >= 5U) {
            return;
        }
        prepare_register();
        break;
    case DISP_START:
        scl(false);
        display_bus.state = DISP_SETUP;
        break;
    case DISP_SETUP:
        index = display_bus.bit % 9U;
        sda(index == 8U ||
            (display_bus.bytes[display_bus.bit / 9U] & (0x80U >> index)) != 0U);
        display_bus.state = DISP_CLOCK;
        break;
    case DISP_CLOCK:
        scl(true);
        display_bus.state = DISP_FALL;
        break;
    case DISP_FALL:
        if ((DISPLAY_SCL_GPIO_Port->IDR & DISPLAY_SCL_Pin) == 0U ||
            (((display_bus.bit % 9U) == 8U) &&
             ((DISPLAY_SDA_GPIO_Port->IDR & DISPLAY_SDA_Pin) != 0U))) {
            display_bus.nack = true;
        }
        scl(false);
        ++display_bus.bit;
        display_bus.state = (display_bus.nack || display_bus.bit == 18U)
                            ? DISP_STOP_LOW : DISP_SETUP;
        break;
    case DISP_STOP_LOW:
        sda(false);
        display_bus.state = DISP_STOP_CLOCK;
        break;
    case DISP_STOP_CLOCK:
        scl(true);
        display_bus.state = DISP_STOP_RELEASE;
        break;
    case DISP_STOP_RELEASE:
        sda(true);
        ++display_bus.reg;
        display_bus.state = DISP_IDLE;
        display_bus.retry = display_bus.nack;
        display_bus.last_try = now;
        break;
    default:
        break;
    }
    display_bus.edge = DWT->CYCCNT;
}

static uint8_t mode;
static uint16_t period;
static uint32_t origin;

static void status_led(uint32_t now)
{
    bool on = mode == 1U;
    if (mode == 2U) {
        uint32_t phase = (uint32_t)(now - origin) % period;
        origin = now - phase;
        on = phase < ((period + 1U) / 2U);
    }
    STATUS_LED_N_GPIO_Port->BSRR = on ? ((uint32_t)STATUS_LED_N_Pin << 16) : STATUS_LED_N_Pin;
}

void LightAux_Set(uint16_t lamp_id, bool display, uint8_t led_mode,
                  uint16_t led_period_ms, bool fan)
{
    if (lamp_id > 9999U) {
        display = false;
    }
    if (display != display_bus.requested_on || lamp_id != display_bus.requested_id) {
        display_bus.requested_id = lamp_id;
        display_bus.requested_on = display;
        display_bus.dirty = true;
    }
    if (led_period_ms < 2U) {
        led_period_ms = 2U;
    }
    if (led_mode != mode || led_period_ms != period) {
        mode = led_mode;
        period = led_period_ms;
        origin = HAL_GetTick();
        status_led(origin);
    }
    FAN_EN_GPIO_Port->BSRR = fan ? FAN_EN_Pin : ((uint32_t)FAN_EN_Pin << 16);
}

void LightAux_Init(void)
{
    /* 当前 F407 的 APB1 分频大于 1 时，TIM7 输入时钟为 PCLK1 的两倍。
     * TIM7 以 1 µs 计数，DWT 以核心周期检查单总线超时和显示边沿间隔。 */
    uint32_t timer_hz = HAL_RCC_GetPCLK1Freq();
    if ((RCC->CFGR & RCC_CFGR_PPRE1) != 0U) {
        timer_hz *= 2U;
    }
    cycles_per_us = SystemCoreClock / 1000000U;
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    __HAL_RCC_TIM7_CLK_ENABLE();
    TIM7->CR1 = TIM_CR1_OPM;
    TIM7->PSC = timer_hz / 1000000U - 1U;
    TIM7->EGR = TIM_EGR_UG;
    TIM7->SR = 0U;
    TIM7->DIER = TIM_DIER_UIE;
    HAL_NVIC_ClearPendingIRQ(TIM7_IRQn);
    HAL_NVIC_SetPriority(TIM7_IRQn, 5U, 0U);
    HAL_NVIC_EnableIRQ(TIM7_IRQn);

    dq(true);
    wire = W_IDLE;
    valid = false;
    wire_ms = HAL_GetTick() - RETRY_MS;
    sda(true);
    scl(true);
    display_bus.state = DISP_IDLE;
    display_bus.edge = DWT->CYCCNT;
    display_bus.retry = false;
    display_bus.dirty = true;
    period = 0U;
    LightAux_Set(0U, false, 0U, 1000U, false);
}

void LightAux_Poll(void)
{
    uint32_t now = HAL_GetTick();
    status_led(now);
    poll_sensor(now);
    poll_display(now);
}
