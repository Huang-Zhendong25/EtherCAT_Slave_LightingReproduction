#ifndef PWM_FAKE_MAIN_H
#define PWM_FAKE_MAIN_H

/* Offline-only register stand-ins. Never add this directory to Keil. */
#include <stdint.h>
#include <stddef.h>
typedef struct { uint32_t CR, FCR, PAR, M0AR, NDTR; } FakeStream;
typedef struct { uint32_t HISR, HIFCR; } FakeDma;
typedef struct { uint32_t PSC, ARR, SR, CR1, DIER, RCR, EGR, CNT, CCR1; } FakeTimer;
typedef struct { uint32_t BSRR; } FakeGpio;
extern FakeDma dma;
extern FakeStream stream;
extern FakeTimer t1, t2;
extern FakeGpio pb, pd;
extern uint32_t irqMask;
void CheckDmb(void);
void ClearDmaFlags(void);
void CheckLdacPulse(void);
#define __get_PRIMASK() irqMask
#define __disable_irq() (irqMask=1)
#define __set_PRIMASK(x) (irqMask=(x))
#define __DMB() CheckDmb()
#define __DSB() ClearDmaFlags()
#define __NOP() CheckLdacPulse()
#define __HAL_RCC_TIM1_CLK_ENABLE() ((void)0)
#define __HAL_RCC_DMA2_CLK_ENABLE() ((void)0)
#define __HAL_RCC_TIM1_FORCE_RESET() ((void)0)
#define __HAL_RCC_TIM1_RELEASE_RESET() ((void)0)
#define HAL_NVIC_SetPriority(a,b,c) ((void)0)
#define HAL_NVIC_EnableIRQ(a) ((void)0)
#define NVIC_ClearPendingIRQ(a) ((void)0)
#define DMA2 (&dma)
#define DMA2_Stream5 (&stream)
#define TIM1 (&t1)
#define TIM2 (&t2)
#define GPIOB (&pb)
#define GPIOD (&pd)
#define DAC1_LDAC_N_Pin 32U
#define DAC2_LDAC_N_Pin 16U
#define DMA_HISR_TCIF5 (1U<<11)
#define DMA_HISR_TEIF5 (1U<<9)
#define DMA_HISR_DMEIF5 (1U<<8)
#define DMA_HIFCR_CTCIF5 DMA_HISR_TCIF5
#define DMA_HIFCR_CHTIF5 (1U<<10)
#define DMA_HIFCR_CTEIF5 DMA_HISR_TEIF5
#define DMA_HIFCR_CDMEIF5 DMA_HISR_DMEIF5
#define DMA_HIFCR_CFEIF5 (1U<<6)
#define DMA_SxCR_CHSEL_2 (1U<<27)
#define DMA_SxCR_CHSEL_1 (1U<<26)
#define DMA_SxCR_PL_1 (1U<<17)
#define DMA_SxCR_PL_0 (1U<<16)
#define DMA_SxCR_PSIZE_1 (1U<<12)
#define DMA_SxCR_MSIZE_1 (1U<<14)
#define DMA_SxCR_PINC (1U<<9)
#define DMA_SxCR_TCIE (1U<<4)
#define DMA_SxCR_TEIE (1U<<2)
#define DMA_SxCR_DMEIE (1U<<1)
#define DMA_SxCR_EN 1U
#define TIM_CR1_ARPE 128U
#define TIM_CR1_URS 4U
#define TIM_CR1_CEN 1U
#define TIM_EGR_UG 1U
#define TIM_DIER_UDE 256U

#endif
