/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.h
  * @brief          : Header for main.c file.
  *                   This file contains the common defines of the application.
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

/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef __MAIN_H
#define __MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

/* Includes ------------------------------------------------------------------*/
#include "stm32f4xx_hal.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Exported types ------------------------------------------------------------*/
/* USER CODE BEGIN ET */

/* USER CODE END ET */

/* Exported constants --------------------------------------------------------*/
/* USER CODE BEGIN EC */

/* USER CODE END EC */

/* Exported macro ------------------------------------------------------------*/
/* USER CODE BEGIN EM */

/* USER CODE END EM */

/* Exported functions prototypes ---------------------------------------------*/
void Error_Handler(void);

/* USER CODE BEGIN EFP */

/* USER CODE END EFP */

/* Private defines -----------------------------------------------------------*/
#define ECAT_EEPROM_LOADED_Pin GPIO_PIN_2
#define ECAT_EEPROM_LOADED_GPIO_Port GPIOE
#define TEMP_DQ_Pin GPIO_PIN_3
#define TEMP_DQ_GPIO_Port GPIOE
#define EXT_TRIG_IN_Pin GPIO_PIN_0
#define EXT_TRIG_IN_GPIO_Port GPIOC
#define EXT_TRIG_IN_EXTI_IRQn EXTI0_IRQn
#define ECAT_SYNC0_Pin GPIO_PIN_0
#define ECAT_SYNC0_GPIO_Port GPIOA
#define ECAT_IRQ_N_Pin GPIO_PIN_1
#define ECAT_IRQ_N_GPIO_Port GPIOA
#define ECAT_IRQ_N_EXTI_IRQn EXTI1_IRQn
#define STATUS_LED_N_Pin GPIO_PIN_3
#define STATUS_LED_N_GPIO_Port GPIOA
#define ECAT_SPI_SCK_Pin GPIO_PIN_5
#define ECAT_SPI_SCK_GPIO_Port GPIOA
#define ECAT_SPI_MISO_Pin GPIO_PIN_6
#define ECAT_SPI_MISO_GPIO_Port GPIOA
#define ECAT_SPI_MOSI_Pin GPIO_PIN_7
#define ECAT_SPI_MOSI_GPIO_Port GPIOA
#define ECAT_CS_N_Pin GPIO_PIN_4
#define ECAT_CS_N_GPIO_Port GPIOC
#define EDGE_R_PWM_Pin GPIO_PIN_7
#define EDGE_R_PWM_GPIO_Port GPIOE
#define EDGE_G_PWM_Pin GPIO_PIN_8
#define EDGE_G_PWM_GPIO_Port GPIOE
#define EDGE_B_PWM_Pin GPIO_PIN_9
#define EDGE_B_PWM_GPIO_Port GPIOE
#define EDGE_W_PWM_Pin GPIO_PIN_10
#define EDGE_W_PWM_GPIO_Port GPIOE
#define RING_R_PWM_Pin GPIO_PIN_11
#define RING_R_PWM_GPIO_Port GPIOE
#define RING_G_PWM_Pin GPIO_PIN_12
#define RING_G_PWM_GPIO_Port GPIOE
#define RING_B_PWM_Pin GPIO_PIN_13
#define RING_B_PWM_GPIO_Port GPIOE
#define RING_W1_PWM_Pin GPIO_PIN_14
#define RING_W1_PWM_GPIO_Port GPIOE
#define RING_W2_PWM_Pin GPIO_PIN_15
#define RING_W2_PWM_GPIO_Port GPIOE
#define DAC2_SCL_Pin GPIO_PIN_10
#define DAC2_SCL_GPIO_Port GPIOB
#define DAC2_SDA_Pin GPIO_PIN_11
#define DAC2_SDA_GPIO_Port GPIOB
#define FAN_EN_Pin GPIO_PIN_12
#define FAN_EN_GPIO_Port GPIOB
#define CENTER_R_PWM_Pin GPIO_PIN_8
#define CENTER_R_PWM_GPIO_Port GPIOD
#define CENTER_G_PWM_Pin GPIO_PIN_9
#define CENTER_G_PWM_GPIO_Port GPIOD
#define CENTER_B1_PWM_Pin GPIO_PIN_10
#define CENTER_B1_PWM_GPIO_Port GPIOD
#define CENTER_W1_PWM_Pin GPIO_PIN_11
#define CENTER_W1_PWM_GPIO_Port GPIOD
#define CENTER_W2_PWM_Pin GPIO_PIN_12
#define CENTER_W2_PWM_GPIO_Port GPIOD
#define CENTER_A_PWM_Pin GPIO_PIN_13
#define CENTER_A_PWM_GPIO_Port GPIOD
#define CENTER_C_PWM_Pin GPIO_PIN_14
#define CENTER_C_PWM_GPIO_Port GPIOD
#define CENTER_B2_PWM_Pin GPIO_PIN_15
#define CENTER_B2_PWM_GPIO_Port GPIOD
#define SPARE_PWM_Pin GPIO_PIN_6
#define SPARE_PWM_GPIO_Port GPIOC
#define VCSEL_TRIG_OUT_Pin GPIO_PIN_8
#define VCSEL_TRIG_OUT_GPIO_Port GPIOC
#define DAC3_SDA_Pin GPIO_PIN_9
#define DAC3_SDA_GPIO_Port GPIOC
#define DAC3_SCL_Pin GPIO_PIN_8
#define DAC3_SCL_GPIO_Port GPIOA
#define CAM_TRIG_OUT_Pin GPIO_PIN_9
#define CAM_TRIG_OUT_GPIO_Port GPIOA
#define CAM_FOCUS_Pin GPIO_PIN_10
#define CAM_FOCUS_GPIO_Port GPIOA
#define DISPLAY_SDA_Pin GPIO_PIN_11
#define DISPLAY_SDA_GPIO_Port GPIOA
#define DISPLAY_SCL_Pin GPIO_PIN_12
#define DISPLAY_SCL_GPIO_Port GPIOA
#define DAC3_LDAC_N_Pin GPIO_PIN_3
#define DAC3_LDAC_N_GPIO_Port GPIOB
#define DAC2_LDAC_N_Pin GPIO_PIN_4
#define DAC2_LDAC_N_GPIO_Port GPIOB
#define DAC1_LDAC_N_Pin GPIO_PIN_5
#define DAC1_LDAC_N_GPIO_Port GPIOB
#define DAC1_SCL_Pin GPIO_PIN_6
#define DAC1_SCL_GPIO_Port GPIOB
#define DAC1_SDA_Pin GPIO_PIN_7
#define DAC1_SDA_GPIO_Port GPIOB

/* USER CODE BEGIN Private defines */

/* USER CODE END Private defines */

#ifdef __cplusplus
}
#endif

#endif /* __MAIN_H */
