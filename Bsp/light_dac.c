#include "light_dac.h"
#include "light_wave.h"
#include "i2c.h"

#define DAC_ADDRESS        (0x60U << 1)
#define DAC_TIMEOUT_MS     5U
#define DAC_MAX_CODE       2470U
#define DAC_SETTLE_MS      1U
#define DAC_LDAC_PINS      (DAC1_LDAC_N_Pin | DAC2_LDAC_N_Pin)

typedef struct {
    uint16_t ma;
    uint16_t code;
} DacPoint;

/* LM3409 连续导通模式（CCM）的标称估计，取 Rsns = 160 mΩ、DAC 步长 0.5 mV、
 * IADJ 偏移 +5 mV。导通平均电流加半个峰峰值纹波，得到估算的电感峰值电流。
 * N = round(1.6 * (I_on_mA + ripple_mA/2) - 10)。
 * 纹波峰峰值取 R/G/B 和 W1 为 193.73 mA、W2 为 200.31 mA、A/C 为 201.86 mA。
 * W1、W2 共用同一码值，初表采用两支路纹波的均值。
 * 表端点仅限定模型范围。板测后请换成严格递增的实测电流与码值对，并更新标定版本。 */
static const DacPoint curve[LIGHT_CHANNELS][4] = {
    { {100,305}, {500,945}, {1000,1745}, {1400,2385} }, /* R */
    { {100,305}, {500,945}, {1000,1745}, {1400,2385} }, /* G */
    { {100,305}, {500,945}, {1000,1745}, {1400,2385} }, /* B1 + B2 */
    { {110,324}, {500,948}, {1000,1748}, {1400,2388} }, /* W1 + W2 */
    { {110,327}, {500,951}, {1000,1751}, {1400,2391} }, /* A */
    { {110,327}, {500,951}, {1000,1751}, {1400,2391} }  /* C */
};

static volatile uint8_t enabledMask;

static bool EncodeChannel(unsigned channel, uint16_t ma, uint16_t *out)
{
    const DacPoint *row = curve[channel];
    const unsigned count = sizeof(curve[0]) / sizeof(curve[0][0]);
    unsigned i;
    if (ma == 0U) {
        *out = 0U;
        return true;
    }
    if (ma < row[0].ma || ma > row[count - 1U].ma || row[0].code == 0U) {
        return false;
    }
    for (i = 1; i < count; ++i) {
        const DacPoint *a = &row[i - 1U];
        const DacPoint *b = &row[i];
        if (b->ma <= a->ma || b->code <= a->code || b->code > DAC_MAX_CODE) {
            return false;
        }
        if (ma <= b->ma) {
            /* 在相邻标定点间线性插值，除法前加半个区间以四舍五入，不向表外延伸。 */
            const uint32_t span = b->ma - a->ma;
            const uint32_t delta = (uint32_t)(ma - a->ma) * (b->code - a->code);
            *out = (uint16_t)(a->code + (delta + span / 2U) / span);
            return true;
        }
    }
    return false;
}

bool LightDac_Encode(const uint16_t ma[6], uint16_t code[6])
{
    unsigned ch;
    uint16_t result[LIGHT_CHANNELS];
    if (ma == NULL || code == NULL) {
        return false;
    }
    for (ch = 0; ch < LIGHT_CHANNELS; ++ch) {
        if (!EncodeChannel(ch, ma[ch], &result[ch])) {
            return false;
        }
    }
    for (ch = 0; ch < LIGHT_CHANNELS; ++ch) {
        code[ch] = result[ch];
    }
    return true;
}

/* MCP4728 数据手册 DS22187E 图 5-8、5-15。Multi-Write 只写易失输入寄存器，
 * UDAC = 1 使输出等到 LDAC 下降沿再更新。读回时，每通道前 3 字节为输入
 * 寄存器、后 3 字节为 EEPROM，校验时按 6 字节跨距取前半段。 */
static bool StageDac(I2C_HandleTypeDef *bus, const uint16_t code[4])
{
    uint8_t tx[12];
    uint8_t rx[24];
    unsigned i;
    for (i = 0; i < 4U; ++i) {
        tx[3U*i]      = (uint8_t)(0x41U | (i << 1));
        tx[3U*i + 1U] = (uint8_t)(0x80U | (code[i] >> 8));
        tx[3U*i + 2U] = (uint8_t)code[i];
    }
    if (HAL_I2C_Master_Transmit(bus, DAC_ADDRESS, tx, sizeof(tx), DAC_TIMEOUT_MS) != HAL_OK ||
        HAL_I2C_Master_Receive(bus, DAC_ADDRESS, rx, sizeof(rx), DAC_TIMEOUT_MS) != HAL_OK) {
        return false;
    }
    for (i = 0; i < 4U; ++i) {
        const uint8_t *in = &rx[6U*i];
        if ((in[0] & 0xB0U) != (0x80U | (i << 4)) ||
            in[1] != tx[3U*i + 1U] || in[2] != tx[3U*i + 2U]) {
            return false;
        }
    }
    return true;
}

void LightDac_Init(void)
{
    enabledMask = 0U;
    GPIOB->BSRR = DAC_LDAC_PINS;
}

bool LightDac_Set(const uint16_t ma[6])
{
    uint16_t code[6];
    uint16_t ac[4] = {0, 0, 0, 0};
    uint8_t mask = 0;
    unsigned i;
    /* 先清除全部使能位。第一片写 RGBW，第二片写 A、C 和两个零，均读回正确后再同步锁存。 */
    enabledMask = 0U;
    GPIOB->BSRR = DAC_LDAC_PINS;
    if (!LightDac_Encode(ma, code)) {
        return false;
    }
    ac[0] = code[4];
    ac[1] = code[5];
    if (!StageDac(&hi2c1, code) || !StageDac(&hi2c2, ac)) {
        return false;
    }
    GPIOB->BSRR = (uint32_t)DAC_LDAC_PINS << 16;
    for (i = 0; i < 64U; ++i) {
        __NOP();
    }
    GPIOB->BSRR = DAC_LDAC_PINS;
    /* IADJ 的标称 RC 时间常数为 100 µs。此处预留稳定时间，
     * 实际电流和振荡情况仍需测量，寄存器读回只能核对配置。 */
    HAL_Delay(DAC_SETTLE_MS);
    for (i = 0; i < LIGHT_CHANNELS; ++i) {
        if (code[i] != 0U) {
            mask |= (uint8_t)(1U << i);
        }
    }
    enabledMask = mask;
    return true;
}

uint8_t LightDac_EnabledMask(void)
{
    return enabledMask;
}
