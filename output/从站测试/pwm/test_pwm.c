#include "i2c.h"
#include "light_wave.h"
#include "light_pwm.h"
#include "light_dac.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

FakeDma dma;
FakeStream stream;
FakeTimer t1, t2;
FakeGpio pb, pd;
I2C_HandleTypeDef hi2c1, hi2c2;
uint32_t irqMask;
static int interruptPrepare;
static unsigned settled, holdR;

void CheckDmb(void)
{
    if (!irqMask && interruptPrepare) {
        interruptPrepare = 0;
        LightPwm_Off();
    }
}
void ClearDmaFlags(void)
{
    dma.HISR &= ~dma.HIFCR;
    dma.HIFCR = 0;
}

void CheckLdacPulse(void)
{
    assert(0 && "No LDAC pulse is needed for immediate, volatile writes");
}

static void CheckBlank(void)
{
    assert(pb.BSRR == (DAC1_LDAC_N_Pin | DAC2_LDAC_N_Pin));
    assert(pd.BSRR == LIGHT_CENTER_RESET && !(stream.CR & DMA_SxCR_EN));
    assert(!(t1.DIER & TIM_DIER_UDE));
    assert(LightDac_EnabledMask() == 0);
}

void HAL_Delay(uint32_t ms)
{
    CheckBlank();
    assert(ms >= 1);
    ++settled;
}

uint32_t HAL_I2C_GetError(I2C_HandleTypeDef *bus) { return bus->error; }

int HAL_I2C_DeInit(I2C_HandleTypeDef *bus)
{
    CheckBlank();
    ++bus->deinit;
    bus->next = 0;
    bus->error = 0;
    return HAL_OK;
}

int HAL_I2C_Init(I2C_HandleTypeDef *bus)
{
    ++bus->init;
    return bus->initFail;
}

int HAL_I2C_Master_Transmit(I2C_HandleTypeDef *bus, uint16_t addr, uint8_t *p,
                            uint16_t count, uint32_t timeout)
{
    const unsigned i = bus->next;
    CheckBlank();
    assert(count == 3 && addr == 0xC0 && timeout == 10 && i < 4);
    /* Multi-Write only, UDAC=0, VREF internal, normal operation, gain x1. */
    assert(p[0] == (0x40 | (i << 1)) && (p[1] & 0xF0) == 0x80);
    ++bus->tx;
    if (bus->txFailures && bus->txFailChannel == i + 1U) {
        --bus->txFailures;
        bus->error = 4; /* HAL_I2C_ERROR_AF */
        return 1;
    }
    /* Simulate an acknowledged write that still reads back the previous R code. */
    if (bus == &hi2c1 && i == 0 && holdR) {
        --holdR;
    } else {
        memcpy(bus->data + i * 3U, p, count);
    }
    ++bus->next;
    return HAL_OK;
}

int HAL_I2C_Master_Receive(I2C_HandleTypeDef *bus, uint16_t addr, uint8_t *p,
                           uint16_t count, uint32_t timeout)
{
    unsigned i;
    CheckBlank();
    assert(count == 24 && addr == 0xC0 && timeout == 10 && bus->next == 4);
    bus->next = 0;
    ++bus->rx;
    if (bus->rxFailures) {
        --bus->rxFailures;
        bus->error = 0x20; /* HAL_I2C_ERROR_TIMEOUT */
        return 1;
    }
    memset(p, 0xFF, count);
    for (i = 0; i < 4; ++i) {
        p[6*i] = (uint8_t)(0xC0 | (i << 4));
        p[6*i+1] = bus->data[3*i+1];
        p[6*i+2] = bus->data[3*i+2];
    }
    if (bus->badReads) {
        --bus->badReads;
        p[bus->badByte] ^= 1;
    }
    return HAL_OK;
}

static void ResetBuses(void)
{
    memset(&hi2c1, 0, sizeof(hi2c1));
    memset(&hi2c2, 0, sizeof(hi2c2));
    settled = holdR = 0;
}

static void CheckDacFailure(uint32_t error, uint16_t detail)
{
    CheckBlank();
    assert(settled == 0);
    assert(LightDac_LastError() == error && LightDac_LastDetail() == detail);
}

static void TestChanges(void)
{
    unsigned i;
    uint16_t ma[6] = {100,0,0,0,0,0};
    const uint16_t duty[6] = {1,0,0,0,0,0};
    ResetBuses();
    assert(LightDac_Set(ma));
    assert(hi2c1.data[1] == 0x81 && hi2c1.data[2] == 0x31);
    ma[0] = 140;
    holdR = 2;
    settled = 0;
    assert(!LightDac_Set(ma));
    CheckDacFailure(0x01057131U, 0x0201U);
    assert(!LightPwm_Prepare(duty));
    holdR = 1;
    assert(LightDac_Set(ma) && LightDac_EnabledMask() == 1);
    assert(hi2c1.rx == 5 && hi2c1.tx == 20);
    assert(!LightDac_LastError() && !LightDac_LastDetail());
    assert(hi2c1.data[1] == 0x81 && hi2c1.data[2] == 0x71);
    for (i = 0; i < 100; ++i) {
        ma[0] = i & 1U ? 140 : 100;
        assert(LightDac_Set(ma) && LightDac_EnabledMask() == 1);
        assert(hi2c1.data[1] == 0x81 && hi2c1.data[2] == (i & 1U ? 0x71 : 0x31));
    }
    assert(hi2c1.rx == 105 && hi2c1.tx == 420 && !hi2c2.tx);
}

static void TestDac(void)
{
    unsigned ch, i;
    uint16_t ma[6] = {1000,1000,1000,1000,1000,1000}, code[6];
    const uint16_t expected[6] = {1745,1745,1745,1748,1751,1751};
    LightDac_Init();
    assert(LightDac_EnabledMask() == 0);
    assert(LightDac_Encode(ma, code));
    assert(memcmp(code, expected, sizeof(code)) == 0);
    for (ch = 0; ch < 6; ++ch) {
        uint16_t previous = 0;
        const unsigned min = ch < 3 ? 100U : 110U;
        for (i = 0; i <= 65535; ++i) {
            bool valid;
            ma[ch] = (uint16_t)i;
            valid = LightDac_Encode(ma, code);
            assert(valid == (!i || (i >= min && i <= 1400)));
            if (valid) {
                assert((!i && !code[ch]) ||
                       (code[ch] > previous && code[ch] <= 2470));
                previous = code[ch];
            }
        }
        ma[ch] = 1000;
    }
    /* A partial analog update must never release the PWM output mask. */
    hi2c2.txFailChannel = 3;
    hi2c2.txFailures = 2;
    assert(!LightDac_Set(ma));
    assert(hi2c1.tx == 4 && hi2c1.rx == 1 && hi2c1.deinit == 0);
    assert(hi2c2.tx == 6 && hi2c2.rx == 0 && hi2c2.deinit == 1 && hi2c2.init == 1);
    CheckDacFailure(0x02010004U, 0x0203U);
    ResetBuses();
    hi2c1.rxFailures = 2;
    assert(!LightDac_Set(ma));
    assert(hi2c1.tx == 8 && hi2c1.rx == 2 && hi2c1.init == 1 && !hi2c2.tx);
    CheckDacFailure(0x01020020U, 0x0200U);
    ResetBuses();
    hi2c1.rxFailures = hi2c1.initFail = 1;
    assert(!LightDac_Set(ma));
    assert(hi2c1.tx == 4 && hi2c1.rx == 1 && hi2c1.init == 1);
    CheckDacFailure(0x01020020U, 0x0100U);
    for (i = 0; i < 3; ++i) {
        static const uint32_t errors[] = {0x0103E0E1U, 0x01048687U, 0x0105D1D0U};
        ResetBuses();
        hi2c1.badByte = 12 + i;
        hi2c1.badReads = 2;
        assert(!LightDac_Set(ma));
        assert(hi2c1.tx == 8 && hi2c1.rx == 2 && !hi2c1.init && !hi2c2.tx);
        CheckDacFailure(errors[i], 0x0203U);
    }
    /* Invalid input clears the previous diagnosis without reaching the bus. */
    ResetBuses();
    ma[0] = 1;
    assert(!LightDac_Set(ma) && !hi2c1.tx && !hi2c2.tx);
    CheckDacFailure(0, 0);
    ma[0] = 1000;
    /* Both failure types may recover independently on their sole retry. */
    hi2c1.txFailChannel = 4;
    hi2c1.txFailures = hi2c2.badReads = 1;
    hi2c2.badByte = 20; /* Unused DAC channel D, input register LSB. */
    assert(LightDac_Set(ma));
    assert(hi2c1.tx == 8 && hi2c1.rx == 1 && hi2c1.init == 1);
    assert(hi2c2.tx == 8 && hi2c2.rx == 2 && !hi2c2.init);
    assert(!LightDac_LastError() && !LightDac_LastDetail());
    assert(LightDac_EnabledMask() == 63 && settled == 1);
    assert(hi2c1.data[1] == 0x86 && hi2c1.data[2] == 0xD1);
    assert(hi2c1.data[11] == 0xD4);
    assert(hi2c2.data[2] == 0xD7 && hi2c2.data[5] == 0xD7);
    assert(hi2c2.data[8] == 0 && hi2c2.data[11] == 0);
}

static void TestSelectiveDac(void)
{
    uint16_t ma[6] = {1000,0,0,0,0,0};
    ResetBuses();
    hi2c2.txFailChannel = 1;
    hi2c2.txFailures = 2;
    assert(LightDac_Set(ma) && LightDac_EnabledMask() == 1);
    assert(hi2c1.tx == 4 && hi2c1.rx == 1 && !hi2c2.tx && !hi2c2.rx);
    assert(settled == 1);
    ma[0] = 0;
    ma[5] = 1000;
    settled = 0;
    assert(!LightDac_Set(ma));
    assert(hi2c1.tx == 4 && hi2c2.tx == 2 && !hi2c2.rx);
    CheckDacFailure(0x02010004U, 0x0201U);
    ma[5] = 0;
    assert(LightDac_Set(ma) && !LightDac_EnabledMask());
    assert(hi2c1.tx == 4 && hi2c2.tx == 2 && !settled);
    assert(!LightDac_LastError() && !LightDac_LastDetail());
    /* Re-enable with stale register values and ensure all four get rewritten. */
    memset(hi2c2.data, 0xFF, sizeof(hi2c2.data));
    ma[5] = 1000;
    assert(LightDac_Set(ma) && LightDac_EnabledMask() == 32);
    assert(hi2c1.tx == 4 && hi2c2.tx == 6 && hi2c2.rx == 1);
    assert(hi2c2.data[2] == 0 && hi2c2.data[5] == 0xD7);
    assert(hi2c2.data[8] == 0 && hi2c2.data[11] == 0);
    assert(settled == 1);
}

static void TestWave(void)
{
    static uint32_t words[LIGHT_WAVE_WORDS];
    static const uint32_t outputs[6] = {0x100,0x200,0x8400,0x1800,0x2000,0x4000};
    unsigned ch, i, request;
    uint16_t duty[6] = {0};
    for (request = 0; request <= 65535; ++request) {
        const unsigned total = (unsigned)(4000.0 * request / 65535.0 + 0.5);
        assert(LightWave_Time((uint16_t)request) == total);
    }
    /* Sweep every realizable width simultaneously on all six colors.
     * Co-prime offsets exercise coincident and adjacent GPIO transitions. */
    for (request = 0; request <= 4000; ++request) {
        uint32_t state = 0xFFFFU;
        unsigned widths[6] = {0}, totals[6] = {0};
        for (ch = 0; ch < 6; ++ch) {
            const unsigned wanted = (request * (ch + 1U)) % 4001U;
            duty[ch] = (uint16_t)((wanted*65535U + 2000U) / 4000U);
        }
        LightWave_Build(words, duty);
        for (i = 0; i < 4000; ++i) {
            const uint32_t set = words[i] & 0xFFFFU;
            const uint32_t clear = words[i] >> 16;
            assert((set & clear) == 0 && ((set|clear) & 0xFFU) == 0);
            if (i % 500U == 0U) {
                assert((set|clear) == 0xFF00U);
            }
            if (i % 500U > 468U) {
                assert(words[i] == 0);
            }
            state = (state & ~clear) | set;
            for (ch = 0; ch < 6; ++ch) {
                const uint32_t both = state & outputs[ch];
                assert(both == 0 || both == outputs[ch]);
                if (both) {
                    ++widths[ch];
                    ++totals[ch];
                }
                if (i % 500U == 499U) {
                    const unsigned target = LightWave_Time(duty[ch]);
                    assert(widths[ch] == target/8U || widths[ch] == (target+7U)/8U);
                    widths[ch] = 0;
                }
            }
        }
        for (ch = 0; ch < 6; ++ch) {
            assert(totals[ch] == LightWave_Time(duty[ch]));
        }
        assert(words[4000] == 0xFF000000U);
    }
}

static void TestCommits(void)
{
    uint16_t duty[6] = {65535, 7, 8, 9, 0, 0};
    const uint16_t ma[6] = {120,130,0,0,0,0};
    uint32_t bank;
    LightPwm_Init();
    assert(!LightPwm_Failed() && pd.BSRR == 0xFF000000U);
    t2.CCR1 = 0xFFFFFFF0U;
    t2.CNT = t2.CCR1 + 84U;
    interruptPrepare = 1;
    assert(!LightPwm_Prepare(duty));
    assert(!LightPwm_Commit() && LightPwm_Failed());
    LightPwm_Off();
    assert(LightPwm_Prepare(duty));
    assert(!LightPwm_Prepare(duty));
    assert(LightPwm_Commit());
    assert(stream.NDTR == 4001 && ((stream.CR >> 25) & 7) == 6);
    assert((stream.CR & 0x7C0U) == (1U << 9));
    assert(stream.M0AR == (uint32_t)(uintptr_t)&pd.BSRR);
    assert(t1.ARR == 167 && t1.CNT == 168 && (t1.CR1 & 1));
    assert(t1.DIER == TIM_DIER_UDE);
    bank = stream.PAR;
    stream.NDTR = 21;
    pd.BSRR = 0xABCDU;
    assert(LightPwm_Prepare(duty) && LightPwm_Commit());
    assert(stream.PAR != bank && pd.BSRR == 0xABCDU);
    stream.NDTR = 33;
    assert(LightPwm_Prepare(duty) && !LightPwm_Commit());
    assert(LightPwm_Failed() && !(stream.CR & 1) && pd.BSRR == 0xFF000000U);
    LightPwm_Off();
    t2.CNT = t2.CCR1 + 84U*16U + 1U;
    assert(LightPwm_Prepare(duty) && !LightPwm_Commit() && LightPwm_Failed());
    LightPwm_Off();
    t2.CNT = t2.CCR1 + 84U*4U;
    assert(LightPwm_Prepare(duty) && LightPwm_Commit());
    dma.HISR = DMA_HISR_TEIF5;
    LightPwm_DmaIRQ();
    assert(LightPwm_Failed() && t1.DIER == 0);
    LightPwm_Off();
    assert(LightPwm_Prepare(duty) && LightPwm_Commit());
    dma.HISR = DMA_HISR_TCIF5;
    assert(LightPwm_Failed());
    LightPwm_Off();
    assert(LightDac_Set(ma));
    assert(LightDac_EnabledMask() == 3 && !LightPwm_Prepare(duty));
    memset(duty, 0, sizeof(duty));
    assert(LightPwm_Prepare(duty) && LightPwm_Commit());
    LightPwm_Off();
    assert(!LightPwm_Failed() && irqMask == 0);
}

int main(void)
{
    LightPwm_Init();
    TestChanges();
    TestSelectiveDac();
    ResetBuses();
    TestDac();
    TestWave();
    TestCommits();
    puts("PASS  DAC R100/140 changes, stale readback, selection/retry/diagnostics, 65536 duty codes, 4001 pulse sums x 6 colors, DMA/commit/abort mock tests");
    return 0;
}
