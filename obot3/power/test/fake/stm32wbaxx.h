// A stand-in for ST's register header on a PC: the registers the power.wba_*
// modules write, as variables, so that a test can let a board start and look
// at what it wrote (../test_boards.cpp). Only what those modules use is here,
// with the bits where the processor has them (RM0493).
#pragma once
#include <cstdint>

struct GPIO_TypeDef {
    uint32_t MODER = 0, OTYPER = 0, OSPEEDR = 0, PUPDR = 0, IDR = 0, ODR = 0;
    struct Set {                // BSRR: writing sets and clears bits of ODR
        GPIO_TypeDef* port;
        void operator=(uint32_t value) { port->ODR = (port->ODR | (value & 0xFFFF)) & ~(value >> 16); }
    } BSRR{this};
    uint32_t AFR[2] = {0, 0};
};
struct RCC_TypeDef {
    uint32_t CR = 0, AHB2ENR = 0, APB2ENR = 0, APB7ENR = 0, CCIPR1 = 0, CCIPR3 = 0;
};
struct EXTI_TypeDef {
    uint32_t RTSR1 = 0, FTSR1 = 0, RPR1 = 0, FPR1 = 0, EXTICR[4] = {0, 0, 0, 0}, IMR1 = 0;
};
struct USART_TypeDef {
    uint32_t CR1 = 0, CR3 = 0, BRR = 0, ISR = 0, ICR = 0, RDR = 0, TDR = 0;
};
struct SPI_TypeDef {
    uint32_t CR1 = 0, CR2 = 0, CFG1 = 0, CFG2 = 0, SR = 0, IFCR = 0, TXDR = 0;
};

// every pin analog, as after reset but for the debugger's
inline GPIO_TypeDef fake_gpio[3] = {{.MODER = 0xFFFFFFFF}, {.MODER = 0xFFFFFFFF}, {.MODER = 0xFC000000}};
inline RCC_TypeDef fake_rcc;
inline EXTI_TypeDef fake_exti;
inline USART_TypeDef fake_uart[2] = {{.ISR = 1u << 7}, {.ISR = 1u << 7}};       // room to send, nothing received
inline SPI_TypeDef fake_spi = {.SR = 1u << 1 | 1u << 3};                         // takes every byte at once
#define GPIOA   (&fake_gpio[0])
#define GPIOB   (&fake_gpio[1])
#define GPIOC   (&fake_gpio[2])
#define RCC     (&fake_rcc)
#define EXTI    (&fake_exti)
#define LPUART1 (&fake_uart[0])
#define USART1  (&fake_uart[1])
#define SPI3    (&fake_spi)

enum IRQn_Type { EXTI0_IRQn   = 11,
                 USART1_IRQn  = 46,
                 LPUART1_IRQn = 48 };
inline uint8_t fake_irq_priority[80];
inline bool fake_irq_enabled[80];
inline void NVIC_SetPriority(IRQn_Type irq, uint32_t priority) { fake_irq_priority[irq] = static_cast<uint8_t>(priority); }
inline void NVIC_EnableIRQ(IRQn_Type irq) { fake_irq_enabled[irq] = true; }
inline void NVIC_DisableIRQ(IRQn_Type irq) { fake_irq_enabled[irq] = false; }
inline uint32_t fake_primask;
inline uint32_t __get_PRIMASK() { return fake_primask; }
inline void __set_PRIMASK(uint32_t value) { fake_primask = value; }
inline void __disable_irq() { fake_primask = 1; }

#define RCC_CR_HSION             (1u << 8)
#define RCC_AHB2ENR_GPIOAEN      (1u << 0)
#define RCC_AHB2ENR_GPIOBEN      (1u << 1)
#define RCC_AHB2ENR_GPIOCEN      (1u << 2)
#define RCC_APB2ENR_USART1EN     (1u << 14)
#define RCC_APB7ENR_SPI3EN       (1u << 5)
#define RCC_APB7ENR_LPUART1EN    (1u << 6)
#define RCC_CCIPR1_USART1SEL     (3u << 0)
#define RCC_CCIPR1_USART1SEL_1   (2u << 0)
#define RCC_CCIPR3_LPUART1SEL    (3u << 0)
#define RCC_CCIPR3_LPUART1SEL_1  (2u << 0)

#define USART_CR1_UE             (1u << 0)
#define USART_CR1_RE             (1u << 2)
#define USART_CR1_TE             (1u << 3)
#define USART_CR1_RXNEIE_RXFNEIE (1u << 5)
#define USART_CR1_TXEIE_TXFNFIE  (1u << 7)
#define USART_CR1_FIFOEN         (1u << 29)
#define USART_CR3_HDSEL          (1u << 3)
#define USART_ISR_PE             (1u << 0)
#define USART_ISR_FE             (1u << 1)
#define USART_ISR_NE             (1u << 2)
#define USART_ISR_ORE            (1u << 3)
#define USART_ISR_RXNE_RXFNE     (1u << 5)
#define USART_ISR_TC             (1u << 6)
#define USART_ISR_TXE_TXFNF      (1u << 7)

#define SPI_CR1_SPE              (1u << 0)
#define SPI_CR1_CSTART           (1u << 9)
#define SPI_CR1_SSI              (1u << 12)
#define SPI_CFG1_DSIZE_Pos       0
#define SPI_CFG1_MBR_Pos         28
#define SPI_CFG2_COMM_0          (1u << 17)
#define SPI_CFG2_MASTER          (1u << 22)
#define SPI_CFG2_LSBFRST         (1u << 23)
#define SPI_CFG2_CPHA            (1u << 24)
#define SPI_CFG2_CPOL            (1u << 25)
#define SPI_CFG2_SSM             (1u << 26)
#define SPI_CFG2_AFCNTR          (1u << 31)
#define SPI_SR_TXP               (1u << 1)
#define SPI_SR_EOT               (1u << 3)
#define SPI_IFCR_EOTC            (1u << 3)
#define SPI_IFCR_TXTFC           (1u << 4)
