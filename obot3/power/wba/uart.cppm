module;
#include <cstddef>
#include <cstdint>
#include "stm32wbaxx.h"

export module power.wba_uart;
import power.queue;

export {
// LPUART1 and USART1 of an STM32WBA5x, as much as links of small frames need,
// in the manner of power.g5_uart: 8 bits, no parity, the 8 byte fifos on, an
// interrupt for received bytes if wanted. Both run from the 16 MHz internal
// oscillator: the system clock changes between 16 and 32 MHz as the radio
// needs it. The pins are the board's table (power.wba_gpio).
enum class UARTPort : uint8_t {
    LPUART_1,
    USART_1,
};

struct UARTInit {
    UARTPort port = UARTPort::USART_1;
    uint32_t baud = 115'200;
    bool one_wire = false;              // CR3 HDSEL: the receiver listens on the TX pin (which is open drain then)
    bool receive_interrupt = false;     // CR1 RXFNEIE: the port's handler takes the bytes with uart_read()
    uint8_t priority = 13;              // of that interrupt: below everything of the radio's
};

inline constexpr uint32_t uart_kernel_hz = 16'000'000;
inline constexpr uint32_t uart_errors = USART_ISR_PE | USART_ISR_FE | USART_ISR_NE | USART_ISR_ORE;

// (not inline: ST's header has the interrupt controller's functions for one file at a time)
void uart_interrupt_enable(IRQn_Type irq, uint32_t priority) {
    NVIC_SetPriority(irq, priority);
    NVIC_EnableIRQ(irq);
}

template <const UARTInit u>
inline USART_TypeDef* uart_regs() {
    return u.port == UARTPort::LPUART_1 ? LPUART1 : USART1;
}

template <const UARTInit u>
inline void device_uart_config() {
    // LPUART1 divides 256 times its clock, USART1 its clock
    constexpr uint64_t divider = (u.port == UARTPort::LPUART_1 ? 256ull : 1ull) * uart_kernel_hz;
    constexpr uint32_t brr = static_cast<uint32_t>((divider + u.baud / 2) / u.baud);
    static_assert(u.port == UARTPort::LPUART_1 ? (brr >= 0x300 && brr <= 0xFFFFF) : (brr >= 16 && brr <= 0xFFFF), "baud rate out of reach of 16 MHz");
    RCC->CR = RCC->CR | RCC_CR_HSION;
    if constexpr (u.port == UARTPort::LPUART_1) {
        RCC->CCIPR3 = (RCC->CCIPR3 & ~RCC_CCIPR3_LPUART1SEL) | RCC_CCIPR3_LPUART1SEL_1;        // 2: the 16 MHz oscillator
        RCC->APB7ENR = RCC->APB7ENR | RCC_APB7ENR_LPUART1EN;
        (void)RCC->APB7ENR;
    } else {
        RCC->CCIPR1 = (RCC->CCIPR1 & ~RCC_CCIPR1_USART1SEL) | RCC_CCIPR1_USART1SEL_1;
        RCC->APB2ENR = RCC->APB2ENR | RCC_APB2ENR_USART1EN;
        (void)RCC->APB2ENR;
    }
    USART_TypeDef* regs = uart_regs<u>();
    regs->CR1 = 0;
    regs->BRR = brr;
    regs->CR3 = u.one_wire ? USART_CR3_HDSEL : 0;
    regs->CR1 = USART_CR1_FIFOEN | (u.receive_interrupt ? USART_CR1_RXNEIE_RXFNEIE : 0) | USART_CR1_TE | USART_CR1_RE;
    regs->CR1 = regs->CR1 | USART_CR1_UE;
    if constexpr (u.receive_interrupt) {
        uart_interrupt_enable(u.port == UARTPort::LPUART_1 ? LPUART1_IRQn : USART1_IRQn, u.priority);
    }
}

// A received byte, if there is one. Errors (noise while the other end starts
// up, an overrun) are cleared and otherwise left to the frame's check.
template <const UARTInit u>
inline bool uart_read(uint8_t& byte) {
    USART_TypeDef* regs = uart_regs<u>();
    const uint32_t status = regs->ISR;
    if (status & uart_errors) regs->ICR = status & uart_errors;
    if (!(status & USART_ISR_RXNE_RXFNE)) return false;
    byte = static_cast<uint8_t>(regs->RDR);
    return true;
}

// There is room in the fifo for a byte to send
template <const UARTInit u>
inline bool uart_writable() {
    return (uart_regs<u>()->ISR & USART_ISR_TXE_TXFNF) != 0;
}

// Queues a byte to send; false if the fifo is full
template <const UARTInit u>
inline bool uart_write(uint8_t byte) {
    if (!uart_writable<u>()) return false;
    uart_regs<u>()->TDR = byte;
    return true;
}

// The same, waiting a little for room: the fifo empties a byte every 87 us at 115200 baud
template <const UARTInit u>
inline void uart_write(const uint8_t* data, std::size_t length) {
    for (std::size_t k = 0; k < length; k++) {
        for (uint32_t tries = 0; !uart_writable<u>() && tries < 100'000; tries++) {}
        uart_regs<u>()->TDR = data[k];
    }
}

// A one wire port (UARTInit one_wire) shared by two ends that take turns, as
// the dock's data contact. Nothing here waits: what is written goes out a few
// bytes at each poll(), and the port's own echo is thrown away on the way in.
// At 2400 baud a byte takes 4 ms, so with two bytes a poll() and a poll()
// every 20 ms or faster neither this end's fifo (8 bytes) nor the other's fills.
template <const UARTInit u, std::size_t size = 64>
struct OneWire {
    ByteQueue<size> waiting;
    uint32_t echo = 0;

    void write(const uint8_t* data, std::size_t length) {
        for (std::size_t k = 0; k < length && waiting.put(data[k]); k++) {}
    }
    void poll() {
        uint8_t byte;
        for (int k = 0; k < 2 && uart_writable<u>() && waiting.get(byte); k++) {
            uart_regs<u>()->TDR = byte;
            echo++;
        }
    }
    bool read(uint8_t& byte) {
        while (uart_read<u>(byte)) {
            if (echo == 0) return true;
            echo--;         // what we sent ourselves
        }
        return false;
    }
};
}
