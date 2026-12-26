/* Host-only F407 register stand-ins for the real ET1100 port. */
#ifndef TEST_PORT_MAIN_H
#define TEST_PORT_MAIN_H
#include <stdint.h>

static struct { uint32_t IDR, BSRR, PUPDR; } gpio;
static struct { uint32_t CR1, CR2, SR; uint8_t DR; } spi;
static struct { uint32_t CCER, CCMR1, SR; } timer;
#define GPIOA (&gpio)
#define SPI1 (&spi)
#define TIM2 (&timer)
#define ECAT_CS_N_GPIO_Port GPIOA
#define ECAT_SPI_MISO_GPIO_Port GPIOA
#define ECAT_EEPROM_LOADED_GPIO_Port GPIOA
#define ECAT_IRQ_N_GPIO_Port GPIOA
#define ECAT_CS_N_Pin (1U << 4)
#define ECAT_SPI_MISO_Pin (1U << 6)
#define ECAT_EEPROM_LOADED_Pin (1U << 2)
#define ECAT_IRQ_N_Pin (1U << 1)
#define GPIO_PUPDR_PUPD0 3U
#define GPIO_PULLUP 1U
#define GPIO_PULLDOWN 2U

#define SPI_SR_TXE 2U
#define SPI_SR_RXNE 1U
#define SPI_SR_BSY 128U
#define SPI_SR_MODF 32U
#define SPI_SR_OVR 64U
#define SPI_SR_FRE 256U
#define SPI_SR_CRCERR 16U
#define SPI_CR1_MSTR 4U
#define SPI_CR1_CPOL 2U
#define SPI_CR1_CPHA 1U
#define SPI_CR1_DFF (1U << 11)
#define SPI_CR1_LSBFIRST 128U
#define SPI_CR1_SSI (1U << 8)
#define SPI_CR1_SSM (1U << 9)
#define SPI_CR1_RXONLY (1U << 10)
#define SPI_CR1_BIDIMODE (1U << 15)
#define SPI_CR1_CRCEN (1U << 13)
#define SPI_CR1_BR (7U << 3)
#define SPI_CR1_SPE 64U
#define SPI_BAUDRATEPRESCALER_16 (3U << 3)
#define SPI_CR2_FRF 16U
#define SPI_CR2_RXDMAEN 1U
#define SPI_CR2_TXDMAEN 2U
#define SPI_CR2_RXNEIE 64U
#define SPI_CR2_TXEIE 128U
#define SPI_CR2_ERRIE 32U
#define TIM_CCER_CC1E 1U
#define TIM_CCER_CC1P 2U
#define TIM_CCER_CC1NP 8U
#define TIM_CCMR1_CC1S 3U
#define TIM_CCMR1_CC1S_0 1U
#define TIM_SR_CC1IF 2U
#define TIM_SR_CC1OF 512U
#define SET_BIT(reg,bit) ((reg) |= (bit))
#define CLEAR_BIT(reg,bit) ((reg) &= ~(bit))
#define MODIFY_REG(reg,mask,bits) ((reg) = ((reg)&~(mask))|(bits))
#define __IO volatile
#define __DSB() ((void)0)
#define __NOP() ((void)0)
#define __get_IPSR() 0U
#define HAL_GetTick() 0U
#endif
