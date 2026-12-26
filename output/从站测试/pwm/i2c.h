#ifndef PWM_FAKE_I2C_H
#define PWM_FAKE_I2C_H

#include "main.h"
typedef struct {
    uint8_t data[12];
    unsigned tx, rx, next, deinit, init;
    unsigned txFailChannel, txFailures, rxFailures, initFail;
    unsigned badByte, badReads;
    uint32_t error;
} I2C_HandleTypeDef;
extern I2C_HandleTypeDef hi2c1, hi2c2;
#define HAL_OK 0
int HAL_I2C_Master_Transmit(I2C_HandleTypeDef *bus, uint16_t addr, uint8_t *p,
                            uint16_t count, uint32_t timeout);
int HAL_I2C_Master_Receive(I2C_HandleTypeDef *bus, uint16_t addr, uint8_t *p,
                           uint16_t count, uint32_t timeout);
uint32_t HAL_I2C_GetError(I2C_HandleTypeDef *bus);
int HAL_I2C_DeInit(I2C_HandleTypeDef *bus);
int HAL_I2C_Init(I2C_HandleTypeDef *bus);
void HAL_Delay(uint32_t ms);

#endif
