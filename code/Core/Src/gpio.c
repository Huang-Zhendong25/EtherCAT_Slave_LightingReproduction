/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    gpio.c
  * @brief   This file provides code for the configuration
  *          of all used GPIO pins.
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "gpio.h"

/* USER CODE BEGIN 0 */

/* USER CODE END 0 */

/*----------------------------------------------------------------------------*/
/* Configure GPIO                                                             */
/*----------------------------------------------------------------------------*/
/* USER CODE BEGIN 1 */

/* USER CODE END 1 */

/** Configure pins as
        * Analog
        * Input
        * Output
        * EVENT_OUT
        * EXTI
*/
void MX_GPIO_Init(void)
{

  GPIO_InitTypeDef GPIO_InitStruct = {0};

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOE_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_GPIOD_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(TEMP_DQ_GPIO_Port, TEMP_DQ_Pin, GPIO_PIN_SET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOA, STATUS_LED_N_Pin|DISPLAY_SDA_Pin|DISPLAY_SCL_Pin, GPIO_PIN_SET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(ECAT_CS_N_GPIO_Port, ECAT_CS_N_Pin, GPIO_PIN_SET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOE, EDGE_R_PWM_Pin|EDGE_G_PWM_Pin|EDGE_B_PWM_Pin|EDGE_W_PWM_Pin
                          |RING_R_PWM_Pin|RING_G_PWM_Pin|RING_B_PWM_Pin|RING_W1_PWM_Pin
                          |RING_W2_PWM_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(FAN_EN_GPIO_Port, FAN_EN_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOD, CENTER_R_PWM_Pin|CENTER_G_PWM_Pin|CENTER_B1_PWM_Pin|CENTER_W1_PWM_Pin
                          |CENTER_W2_PWM_Pin|CENTER_A_PWM_Pin|CENTER_C_PWM_Pin|CENTER_B2_PWM_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOC, SPARE_PWM_Pin|VCSEL_TRIG_OUT_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOA, CAM_TRIG_OUT_Pin|CAM_FOCUS_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOB, DAC3_LDAC_N_Pin|DAC2_LDAC_N_Pin|DAC1_LDAC_N_Pin, GPIO_PIN_SET);

  /*Configure GPIO pin : ECAT_EEPROM_LOADED_Pin */
  GPIO_InitStruct.Pin = ECAT_EEPROM_LOADED_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(ECAT_EEPROM_LOADED_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : TEMP_DQ_Pin */
  GPIO_InitStruct.Pin = TEMP_DQ_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_OD;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(TEMP_DQ_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : EXT_TRIG_IN_Pin */
  GPIO_InitStruct.Pin = EXT_TRIG_IN_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_RISING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(EXT_TRIG_IN_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : ECAT_IRQ_N_Pin */
  GPIO_InitStruct.Pin = ECAT_IRQ_N_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(ECAT_IRQ_N_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pins : STATUS_LED_N_Pin CAM_TRIG_OUT_Pin CAM_FOCUS_Pin */
  GPIO_InitStruct.Pin = STATUS_LED_N_Pin|CAM_TRIG_OUT_Pin|CAM_FOCUS_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /*Configure GPIO pin : ECAT_CS_N_Pin */
  GPIO_InitStruct.Pin = ECAT_CS_N_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_MEDIUM;
  HAL_GPIO_Init(ECAT_CS_N_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pins : EDGE_R_PWM_Pin EDGE_G_PWM_Pin EDGE_B_PWM_Pin EDGE_W_PWM_Pin
                           RING_R_PWM_Pin RING_G_PWM_Pin RING_B_PWM_Pin RING_W1_PWM_Pin
                           RING_W2_PWM_Pin */
  GPIO_InitStruct.Pin = EDGE_R_PWM_Pin|EDGE_G_PWM_Pin|EDGE_B_PWM_Pin|EDGE_W_PWM_Pin
                          |RING_R_PWM_Pin|RING_G_PWM_Pin|RING_B_PWM_Pin|RING_W1_PWM_Pin
                          |RING_W2_PWM_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
  HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

  /*Configure GPIO pin : FAN_EN_Pin */
  GPIO_InitStruct.Pin = FAN_EN_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(FAN_EN_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pins : CENTER_R_PWM_Pin CENTER_G_PWM_Pin CENTER_B1_PWM_Pin CENTER_W1_PWM_Pin
                           CENTER_W2_PWM_Pin CENTER_A_PWM_Pin CENTER_C_PWM_Pin CENTER_B2_PWM_Pin */
  GPIO_InitStruct.Pin = CENTER_R_PWM_Pin|CENTER_G_PWM_Pin|CENTER_B1_PWM_Pin|CENTER_W1_PWM_Pin
                          |CENTER_W2_PWM_Pin|CENTER_A_PWM_Pin|CENTER_C_PWM_Pin|CENTER_B2_PWM_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
  HAL_GPIO_Init(GPIOD, &GPIO_InitStruct);

  /*Configure GPIO pin : SPARE_PWM_Pin */
  GPIO_InitStruct.Pin = SPARE_PWM_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
  HAL_GPIO_Init(SPARE_PWM_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : VCSEL_TRIG_OUT_Pin */
  GPIO_InitStruct.Pin = VCSEL_TRIG_OUT_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(VCSEL_TRIG_OUT_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pins : DISPLAY_SDA_Pin DISPLAY_SCL_Pin */
  GPIO_InitStruct.Pin = DISPLAY_SDA_Pin|DISPLAY_SCL_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_OD;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /*Configure GPIO pins : DAC3_LDAC_N_Pin DAC2_LDAC_N_Pin DAC1_LDAC_N_Pin */
  GPIO_InitStruct.Pin = DAC3_LDAC_N_Pin|DAC2_LDAC_N_Pin|DAC1_LDAC_N_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_MEDIUM;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /* EXTI interrupt init*/
  HAL_NVIC_SetPriority(EXTI0_IRQn, 4, 0);
  HAL_NVIC_EnableIRQ(EXTI0_IRQn);

  HAL_NVIC_SetPriority(EXTI1_IRQn, 1, 0);
  HAL_NVIC_EnableIRQ(EXTI1_IRQn);

}

/* USER CODE BEGIN 2 */

/* USER CODE END 2 */
