/* Native logic test. No attached hardware, not a timing measurement.
 * From this directory: gcc -std=c99 -Wall -Wextra -Werror -I. test_auxiliary.c -o test_auxiliary.exe */
#include <assert.h>
#include <stdio.h>
#include "../../../code/Bsp/light_aux.c"

static void edge(bool high, unsigned late)
{
    assert((timer.CR1 & TIM_CR1_CEN) != 0U);
    counter.CYCCNT += (timer.ARR + 1U + late) * 168U;
    timer.CR1 &= ~TIM_CR1_CEN;
    timer.SR = TIM_SR_UIF;
    sensor.IDR = high ? TEMP_DQ_Pin : 0U;
    LightAux_TimerIRQ();
    assert(timer.SR == 0U);
}

static void send_command(unsigned word)
{
    unsigned bits = 0;
    assert(wire == W_RESET_RELEASE && timer.ARR == 509U);
    edge(true, 0);
    assert(wire == W_PRESENCE);
    edge(false, 0);
    for (unsigned i = 0; i < 16; i++) {
        assert(wire == W_SLOT);
        edge(true, 0);
        assert(wire == W_TX_RELEASE);
        if (timer.ARR < 10U) bits |= (1U << i);
        edge(false, 0);
    }
    assert(bits == word);
}

static void read_temp(const uint8_t *packet, bool ok, int expected)
{
    int16_t value = 999;
    sensor.IDR = TEMP_DQ_Pin;
    mock_ms += RETRY_MS;
    LightAux_Poll();
    send_command(0x44CCU);
    edge(true, 0); edge(false, 0); edge(false, 0); edge(true, 0);
    assert(wire == W_CONVERTING);
    mock_ms += 759U;
    LightAux_Poll();
    assert(wire == W_CONVERTING);
    mock_ms++;
    LightAux_Poll();
    edge(false, 0); edge(true, 0); edge(true, 0);
    send_command(0xBECCU);
    for (unsigned i = 0; i < 72; ++i) {
        edge(true, 0);
        edge(false, 0);
        edge(packet[i >> 3] & (1U << (i & 7U)), 0);
    }
    edge(true, 0);
    assert(wire == W_COMPLETE);
    LightAux_Poll();
    assert(LightAux_Temperature(&value) == ok);
    assert(value == (ok ? expected : 999));
}

static void display_frame(unsigned expected, bool ack)
{
    unsigned data = 0U;
    for (unsigned i = 0; i < 65U; ++i) {
        counter.CYCCNT += 168U * 5U;
        clk_pin.IDR = DISPLAY_SCL_Pin;
        data_pin.IDR = ack ? 0U : DISPLAY_SDA_Pin;
        if (display_bus.state == DISP_CLOCK) {
            if (display_bus.bit % 9U != 8U) {
                data = (data << 1) | (data_pin.BSRR == DISPLAY_SDA_Pin);
            } else {
                assert(data_pin.BSRR == DISPLAY_SDA_Pin);
            }
        }
        poll_display(mock_ms);
        if (display_bus.state == DISP_IDLE) {
            assert(data == expected);
            assert(display_bus.retry != ack);
            return;
        }
    }
    assert(0);
}

int main(void)
{
    uint8_t positive[] = {0x91,0x01,0x4B,0x46,0x7F,0xFF,0x0C,0x10,0x70};
    uint8_t negative[] = {0x5E,0xFF,0x4B,0x46,0x7F,0xFF,0x0C,0x10,0x6A};
    uint8_t stuck[9] = {0};
    int16_t val;
    mock_ms = UINT32_MAX - 400U;
    counter.CYCCNT = UINT32_MAX - 100000U;
    LightAux_Init();
    assert(timer.PSC == 83U && !LightAux_Temperature(&val));
    read_temp(positive, true, 251);
    assert(!LightAux_Temperature(NULL));
    mock_ms += SAMPLE_MAX_MS;
    assert(!LightAux_Temperature(&val));
    read_temp(negative, true, -101);
    positive[0] ^= 1U;
    read_temp(positive, false, 0);
    read_temp(stuck, false, 0);
    sensor.IDR = TEMP_DQ_Pin;
    mock_ms += RETRY_MS;
    LightAux_Poll();
    edge(true, 0); edge(true, 0);
    assert(wire == W_FAILED);
    LightAux_Poll();
    mock_ms += RETRY_MS;
    LightAux_Poll();
    send_command(0x44CCU);
    edge(true, 0); edge(false, 0); edge(false, 8);
    assert(wire == W_FAILED && sensor.BSRR == TEMP_DQ_Pin);
    mock_ms = UINT32_MAX - 5U;
    LightAux_Init();
    assert(led_pin.BSRR == STATUS_LED_N_Pin);
    assert(fan_pin.BSRR == (FAN_EN_Pin << 16));
    display_frame(0x4800, true);
    LightAux_Set(480, true, 1, 100, true);
    assert(led_pin.BSRR == (STATUS_LED_N_Pin << 16));
    assert(fan_pin.BSRR == FAN_EN_Pin);
    display_frame(0x683F, true);
    display_frame(0x6A66, true);
    display_frame(0x6C7F, true);
    display_frame(0x6E3F, true);
    display_frame(0x4809, true);
    LightAux_Set(480, false, 2, 100, false);
    display_frame(0x48, false);
    mock_ms += 50U;
    LightAux_Set(480, false, 2, 100, false);
    status_led(mock_ms);
    assert(led_pin.BSRR == STATUS_LED_N_Pin);
    assert(fan_pin.BSRR == (FAN_EN_Pin << 16));
    mock_ms += 50U;
    status_led(mock_ms);
    assert(led_pin.BSRR == (STATUS_LED_N_Pin << 16));
    mock_ms += RETRY_MS;
    display_frame(0x4800, true);
    puts("PASS: TIM7, DS18B20 conversion/CRC/negative/timeout, TM1650 0480/NACK, LED/fan, wraps");
    return 0;
}
