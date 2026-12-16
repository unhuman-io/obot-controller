module;
#include <cstddef>
#include <cstdint>
#include "stm32wbaxx.h"

export module power.wba_spi;

export {
// SPI3 of an STM32WBA5x as a master that only sends, 8 bits at a time: what
// a display needs. Chip select is the caller's (a pin of its own); the clock
// and data pins are the board's table (power.wba_gpio).
struct SPIInit {
    uint8_t instance = 3;
    uint8_t divide_log2 = 5;        // of the processor's clock: 5 = / 32, 1 MHz from 32 (0.5 when the radio has the clock at 16)
    bool lsb_first = false;
    bool clock_idle_high = false;   // CPOL
    bool second_edge = false;       // CPHA: false, data is taken on the first edge of the clock
};

template <const SPIInit s>
inline SPI_TypeDef* spi_regs() {
    static_assert(s.instance == 3, "SPI3");
    return SPI3;
}

template <const SPIInit s>
inline void device_spi_config() {
    static_assert(s.divide_log2 >= 1 && s.divide_log2 <= 8, "the clock divided by 2 to 256");
    SPI_TypeDef* regs = spi_regs<s>();
    RCC->APB7ENR = RCC->APB7ENR | RCC_APB7ENR_SPI3EN;
    (void)RCC->APB7ENR;
    // Chip select is not ours (CFG2 SSM); SSI says "no other master has selected us", and has to
    // say so before this port is made a master, or it takes itself for a slave again (mode fault)
    regs->CR1 = SPI_CR1_SSI;
    regs->CFG1 = static_cast<uint32_t>(s.divide_log2 - 1) << SPI_CFG1_MBR_Pos | 7u << SPI_CFG1_DSIZE_Pos;       // 8 bits, a byte at a time into the fifo
    // master, sends only; AFCNTR: the pins stay driven between transfers, the clock at its idle level
    regs->CFG2 = SPI_CFG2_AFCNTR | SPI_CFG2_SSM | SPI_CFG2_MASTER | SPI_CFG2_COMM_0 | (s.lsb_first ? SPI_CFG2_LSBFRST : 0) |
                 (s.clock_idle_high ? SPI_CFG2_CPOL : 0) | (s.second_edge ? SPI_CFG2_CPHA : 0);
}

// Sends and waits until the last bit is out. False if the port did not take
// the bytes in the time they should need many times over.
template <const SPIInit s>
inline bool spi_write(const uint8_t* data, std::size_t length) {
    SPI_TypeDef* regs = spi_regs<s>();
    constexpr uint32_t patience = 200'000;
    if (length == 0 || length > 0xFFFF) return false;
    bool ok = true;
    regs->CR2 = static_cast<uint32_t>(length);
    regs->CR1 = regs->CR1 | SPI_CR1_SPE;
    regs->CR1 = regs->CR1 | SPI_CR1_CSTART;
    for (std::size_t k = 0; k < length && ok; k++) {
        uint32_t tries = 0;
        while (!(regs->SR & SPI_SR_TXP) && tries < patience) tries++;
        ok = tries < patience;
        if (ok) *reinterpret_cast<volatile uint8_t*>(&regs->TXDR) = data[k];
    }
    for (uint32_t tries = 0; ok && !(regs->SR & SPI_SR_EOT); tries++) ok = tries < patience;
    regs->IFCR = SPI_IFCR_EOTC | SPI_IFCR_TXTFC;
    regs->CR1 = regs->CR1 & ~SPI_CR1_SPE;
    return ok;
}
}
