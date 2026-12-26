#include "light_dac.h"
#include "light_wave.h"
#include "i2c.h"

#define DAC_ADDRESS        (0x60U << 1)
#define DAC_TIMEOUT_MS     10U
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
static volatile uint32_t lastError;
static volatile uint16_t lastDetail;

enum {
    DAC_TX = 1,
    DAC_RX = 2,
    DAC_HEADER = 3,
    DAC_HIGH = 4,
    DAC_LOW = 5
};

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

static bool DacFailure(unsigned chip, unsigned attempt, unsigned channel,
                       unsigned stage, uint32_t reason)
{
    lastDetail = (uint16_t)((attempt << 8) | channel);
    lastError = (chip << 24) | (stage << 16) | (reason & 0xFFFFU);
    return false;
}

/* MCP4728 DS22187E 表 4-5、§5.6.2、图 5-15。LDAC 保持高，Multi-Write
 * 的 UDAC=0 让该通道在最后的 ACK 后立即更新，不依赖读回之后的锁存沿。
 * 只写易失寄存器。每通道读回 6 字节，校验前 3 字节，跳过 EEPROM。 */
static bool WriteAndCheck(I2C_HandleTypeDef *bus, unsigned chip, unsigned attempt,
                          const uint16_t code[4])
{
    uint8_t tx[4][3];
    uint8_t rx[24];
    unsigned i;
    for (i = 0; i < 4U; ++i) {
        tx[i][0] = (uint8_t)(0x40U | (i << 1));
        tx[i][1] = (uint8_t)(0x80U | (code[i] >> 8));
        tx[i][2] = (uint8_t)code[i];
        if (HAL_I2C_Master_Transmit(bus, DAC_ADDRESS, tx[i], sizeof(tx[i]),
                                    DAC_TIMEOUT_MS) != HAL_OK) {
            return DacFailure(chip, attempt, i + 1U, DAC_TX, HAL_I2C_GetError(bus));
        }
    }
    if (HAL_I2C_Master_Receive(bus, DAC_ADDRESS, rx, sizeof(rx), DAC_TIMEOUT_MS) != HAL_OK) {
        return DacFailure(chip, attempt, 0U, DAC_RX, HAL_I2C_GetError(bus));
    }
    for (i = 0; i < 4U; ++i) {
        const uint8_t *in = &rx[6U*i];
        /* RDY=1、POR=1、通道序号、输入寄存器、地址低三位 000。 */
        const uint8_t header = (uint8_t)(0xC0U | (i << 4));
        if (in[0] != header) {
            return DacFailure(chip, attempt, i + 1U, DAC_HEADER, (header << 8) | in[0]);
        }
        if (in[1] != tx[i][1]) {
            return DacFailure(chip, attempt, i + 1U, DAC_HIGH, (tx[i][1] << 8) | in[1]);
        }
        if (in[2] != tx[i][2]) {
            return DacFailure(chip, attempt, i + 1U, DAC_LOW, (tx[i][2] << 8) | in[2]);
        }
    }
    return true;
}

static bool ConfigureDac(I2C_HandleTypeDef *bus, unsigned chip, const uint16_t code[4])
{
    if (WriteAndCheck(bus, chip, 1U, code)) {
        return true;
    }
    /* 仅重置传输失败的专用 I2C 外设。读回不符时直接整片重写一次。
     * 重初始化失败保留第一次传输的错误，不在 SDO 回调中循环等待。 */
    if (((lastError >> 16) & 0xFFU) <= DAC_RX &&
        (HAL_I2C_DeInit(bus) != HAL_OK || HAL_I2C_Init(bus) != HAL_OK)) {
        return false;
    }
    if (!WriteAndCheck(bus, chip, 2U, code)) {
        return false;
    }
    lastError = 0U;
    lastDetail = 0U;
    return true;
}

void LightDac_Init(void)
{
    enabledMask = 0U;
    lastError = 0U;
    lastDetail = 0U;
    GPIOB->BSRR = DAC_LDAC_PINS;
}

bool LightDac_Set(const uint16_t ma[6])
{
    uint16_t code[8] = {0}; /* RGBW、AC 和第二片的两个未用通道。 */
    uint8_t mask = 0;
    unsigned i;
    /* 调用者已先停 PWM 并拉低门控。写入中途失败时模拟电压可能部分更新，
     * 但全部门控保持关闭。每次完整重写所需芯片，全部校验通过后才发布掩码。 */
    LightDac_Init();
    if (!LightDac_Encode(ma, code)) {
        return false;
    }
    for (i = 0; i < LIGHT_CHANNELS; ++i) {
        if (code[i] != 0U) {
            mask |= (uint8_t)(1U << i);
        }
    }
    if (mask == 0U) {
        return true;
    }
    if ((mask & 0x0FU) != 0U && !ConfigureDac(&hi2c1, 1U, code)) {
        return false;
    }
    if ((mask & 0x30U) != 0U && !ConfigureDac(&hi2c2, 2U, &code[4])) {
        return false;
    }
    /* IADJ 的标称 RC 时间常数为 100 µs。此处预留稳定时间，
     * 实际电流和振荡情况仍需测量，寄存器读回只能核对配置。 */
    HAL_Delay(DAC_SETTLE_MS);
    enabledMask = mask;
    return true;
}

uint8_t LightDac_EnabledMask(void)
{
    return enabledMask;
}

uint32_t LightDac_LastError(void)
{
    return lastError;
}

uint16_t LightDac_LastDetail(void)
{
    return lastDetail;
}
