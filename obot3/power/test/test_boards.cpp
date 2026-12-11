// The boards of the radio firmware (../radio/board.h, ../remote/board.h) on a
// PC: each is started against registers that are variables (fake/stm32wbaxx.h)
// and what it wrote is compared with what the board's circuit needs, pin by
// pin, written down here a second time from obot-cad's design files. So a
// slip in a board's table, in a derived board, or in what makes registers of
// the tables is seen before there is a board.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string_view>      // (every header the two boards' headers want, before the first of them imports a module)
#include <type_traits>
#include "stm32wbaxx.h"
#include "../radio/board.h"
#include "../remote/board.h"

static int failures;
#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::printf("%s:%d: %s: %s\n", __FILE__, __LINE__, board_name, #x); \
            failures++; \
        } \
    } while (0)

// what port.h has for a board (../wba/port.c on the processor)
extern "C" uint16_t port_adc_mv(void) { return 1500; }
extern "C" void port_console_init(void) {}
extern "C" void port_console_write(const char*, size_t) {}
extern "C" bool port_console_read(char*) { return false; }

enum Kind { IN,
            OUT,
            ALT,
            ANALOG };
struct Expected {
    char port;
    int pin;
    Kind kind;
    int af = 0;             // ALT
    bool open_drain = false;
    int pull = 0;           // 1 up, 2 down
    int level = -1;         // OUT: what it starts at
    int wake = 0;           // 1 rising, 2 falling, 3 both
};

static void reset() {
    for (GPIO_TypeDef& port : fake_gpio) {
        port.MODER = &port == &fake_gpio[2] ? 0xFC000000 : 0xFFFFFFFF;
        port.OTYPER = port.OSPEEDR = port.PUPDR = port.IDR = port.ODR = port.AFR[0] = port.AFR[1] = 0;
    }
    fake_gpio[0].MODER = 0xABFFFFFF;        // the debugger's pins as after reset
    fake_gpio[0].PUPDR = 0x64000000;
    fake_rcc = {};
    fake_exti = {};
    fake_exti.IMR1 = 0xFFFE0000;            // the processor's own lines: to be left alone
    fake_uart[0] = fake_uart[1] = {.ISR = USART_ISR_TXE_TXFNF};
    fake_spi = {.SR = SPI_SR_TXP | SPI_SR_EOT};
    std::memset(fake_irq_enabled, 0, sizeof fake_irq_enabled);
}

// every pin is what `expected` says, and every pin it does not name is analog with nothing on it
static void check_pins(const char* board_name, std::initializer_list<Expected> expected) {
    uint32_t rising = 0, falling = 0;
    for (int p = 0; p < 3; p++) {
        const GPIO_TypeDef& port = fake_gpio[p];
        for (int i = p == 2 ? 13 : 0; i < 16; i++) {
            Expected want{static_cast<char>('A' + p), i, ANALOG};
            for (const Expected& e : expected) {
                if (e.port == 'A' + p && e.pin == i) want = e;
            }
            const bool ok = (port.MODER >> 2 * i & 3) == static_cast<uint32_t>(want.kind) && (port.OTYPER >> i & 1) == want.open_drain &&
                            (port.PUPDR >> 2 * i & 3) == static_cast<uint32_t>(want.pull) &&
                            (want.kind != ALT || (port.AFR[i / 8] >> 4 * (i % 8) & 15) == static_cast<uint32_t>(want.af)) &&
                            (want.level < 0 || (port.ODR >> i & 1) == static_cast<uint32_t>(want.level));
            if (!ok) {
                std::printf("%s: P%c%d is not as expected (mode %u)\n", board_name, 'A' + p, i, static_cast<unsigned>(port.MODER >> 2 * i & 3));
                failures++;
            }
            if (want.wake) {
                CHECK((fake_exti.EXTICR[i / 4] >> 8 * (i % 4) & 0xFF) == static_cast<uint32_t>(p));
                CHECK(fake_irq_enabled[EXTI0_IRQn + i] && fake_irq_priority[EXTI0_IRQn + i] == 14);
                if (want.wake & 1) rising |= 1u << i;
                if (want.wake & 2) falling |= 1u << i;
            }
        }
    }
    CHECK(fake_exti.RTSR1 == rising && fake_exti.FTSR1 == falling);
    CHECK(fake_exti.IMR1 == (0xFFFE0000 | rising | falling));
    for (int i = 0; i < 16; i++) CHECK(fake_irq_enabled[EXTI0_IRQn + i] == (((rising | falling) >> i & 1) != 0));
    CHECK((fake_rcc.AHB2ENR & 7) == 7);
}

static void check_display(const char* board_name) {
    // SPI3: master, sends only, 8 bits, least significant first, clock / 32, idle low, first edge; left switched off
    CHECK(fake_rcc.APB7ENR & RCC_APB7ENR_SPI3EN);
    CHECK(fake_spi.CFG1 == (4u << 28 | 7u));
    CHECK(fake_spi.CFG2 == (SPI_CFG2_AFCNTR | SPI_CFG2_SSM | SPI_CFG2_MASTER | SPI_CFG2_COMM_0 | SPI_CFG2_LSBFRST));
    CHECK((fake_spi.CR1 & (SPI_CR1_SPE | SPI_CR1_SSI)) == SPI_CR1_SSI);     // (the start bit clears itself on the processor)
    CHECK(fake_spi.CR2 == 2);               // the last transfer: the two bytes that clear the display
}

static void check_dock_port(const char* board_name) {
    // USART1 from the 16 MHz oscillator: 115200 baud, one wire, with its interrupt for both ways
    CHECK((fake_rcc.CR & RCC_CR_HSION) && (fake_rcc.CCIPR1 & 3) == 2 && (fake_rcc.APB2ENR & RCC_APB2ENR_USART1EN));
    CHECK(fake_uart[1].BRR == 139 && fake_uart[1].CR3 == USART_CR3_HDSEL);
    CHECK(fake_uart[1].CR1 == (USART_CR1_FIFOEN | USART_CR1_RXNEIE_RXFNEIE | USART_CR1_TE | USART_CR1_RE | USART_CR1_UE));
    CHECK(fake_irq_enabled[USART1_IRQn] && fake_irq_priority[USART1_IRQn] == 13);
}

template <typename Board>
static void test_controller(const char* board_name, int green_pin) {
    reset();
    Board board;
    board.start();
    check_pins(board_name, {
                               {'B', 0, OUT, 0, true, 0, 0},            // BUS_KILL: the bus held off
                               {'B', 2, OUT, 0, false, 0, 0},           // DCDC_ON: off after a power-on
                               {'B', 15, OUT, 0, true, 0, 1},           // V5_ON: open drain, let go (it follows the 12 V converter)
                               {'A', 8, OUT, 0, true, 0, 1},            // the main controller's reset: let go
                               {'A', 9, OUT, 0, false, 0, 0},           // its boot pin
                               {'B', 5, ALT, 8},                        // LPUART1 TX
                               {'A', 10, ALT, 8},                       // LPUART1 RX
                               {'C', 13, IN, 0, false, 0, -1, 3},       // power button
                               {'B', 13, IN},                           // pairing button
                               {'A', 3, OUT, 0, false, 0, 1},           // red, off
                               {'A', green_pin, OUT, 0, false, 0, 1},   // green
                               {'B', 14, OUT, 0, false, 0, 1},          // blue
                               {'A', 0, ALT, 6},                        // SPI3 SCK
                               {'B', 8, ALT, 6},                        // SPI3 MOSI
                               {'A', 5, OUT, 0, false, 0, 0},           // display chip select: not selected
                               {'B', 9, OUT, 0, false, 0, 1},           // DISP: on, after its memory was cleared
                               {'B', 12, ALT, 7, true, 1},              // the dock's wire
                           });
    check_display(board_name);
    check_dock_port(board_name);
    // LPUART1 from the 16 MHz oscillator: 115200 baud, an interrupt for what comes in
    CHECK((fake_rcc.CCIPR3 & 3) == 2 && (fake_rcc.APB7ENR & RCC_APB7ENR_LPUART1EN));
    CHECK(fake_uart[0].BRR == 35556 && fake_uart[0].CR3 == 0);
    CHECK(fake_uart[0].CR1 == (USART_CR1_FIFOEN | USART_CR1_RXNEIE_RXFNEIE | USART_CR1_TE | USART_CR1_RE | USART_CR1_UE));
    CHECK(fake_irq_enabled[LPUART1_IRQn] && fake_irq_priority[LPUART1_IRQn] == 13);

    // the lights are lit when low; the green one is where this board has it
    board.light(Lights{.red = false, .green = true, .blue = false});
    CHECK((fake_gpio[0].ODR >> green_pin & 1) == 0 && (fake_gpio[0].ODR >> 3 & 1) == 1 && (fake_gpio[1].ODR >> 14 & 1) == 1);
    // the link: a byte from the interrupt to the application, a frame out
    fake_uart[0].ISR |= USART_ISR_RXNE_RXFNE;
    fake_uart[0].RDR = 0xA5;
    uint8_t byte = 0;
    CHECK(!board.link_read(byte));
    fake_uart[0].ISR &= ~USART_ISR_RXNE_RXFNE;       // (the variable does not empty itself as the fifo does)
    fake_uart[0].ISR |= USART_ISR_RXNE_RXFNE;
    board.link_received.put(static_cast<uint8_t>(fake_uart[0].RDR));
    CHECK(board.link_read(byte) && byte == 0xA5 && !board.link_read(byte));
    const uint8_t frame[2] = {1, 2};
    board.link_write(frame, 2);
    CHECK(fake_uart[0].TDR == 2);
    CHECK(board.battery_cv() == 3450);      // 1.5 V at the pin behind 2.2 M / 100 k

    // the converters: the 12 V one driven, the 5 V one let go or held off, never driven high
    CHECK(!board.resumed);
    board.converters(true);
    CHECK((fake_gpio[1].ODR >> 2 & 1) == 1 && (fake_gpio[1].ODR >> 15 & 1) == 1 && (fake_gpio[1].OTYPER >> 15 & 1) == 1);
    board.converters(false);
    CHECK((fake_gpio[1].ODR >> 2 & 1) == 0 && (fake_gpio[1].ODR >> 15 & 1) == 0);

    // A start with the 12 V converter's enable line still high (its capacitor, through a reset):
    // driven high from then on, the rest as after any start
    reset();
    fake_gpio[1].IDR = 1u << 2;
    Board again;
    again.start();
    CHECK(again.resumed && (fake_gpio[1].MODER >> 4 & 3) == 1 && (fake_gpio[1].ODR >> 2 & 1) == 1);
    CHECK((fake_gpio[1].ODR >> 15 & 1) == 1 && (fake_gpio[1].OTYPER >> 15 & 1) == 1 && (fake_gpio[1].ODR & 1) == 0);      // 5 V let go, the bus held off
}

// A pin taken up again after a reset (gpio_keep_high): what it does to the registers
static void test_keep_high() {
    const char* const board_name = "gpio_keep_high";
    const Pin pin{'B', 2};
    // high, pin analog as after reset: the level, then output
    reset();
    fake_gpio[1].IDR = 1u << 2;
    CHECK(gpio_keep_high(pin) && (fake_gpio[1].MODER >> 4 & 3) == 1 && (fake_gpio[1].ODR >> 2 & 1) == 1);
    CHECK((fake_gpio[1].MODER | 3u << 4) == 0xFFFFFFFF && (fake_rcc.AHB2ENR & 7) == 7);      // no other pin touched
    // again, as the application after the bootloader: an output already, read as it is
    CHECK(gpio_keep_high(pin) && (fake_gpio[1].MODER >> 4 & 3) == 1 && (fake_gpio[1].ODR >> 2 & 1) == 1);
    // low: nothing driven, the pin analog as it was found
    reset();
    CHECK(!gpio_keep_high(pin) && fake_gpio[1].MODER == 0xFFFFFFFF && fake_gpio[1].ODR == 0);
    // another pin high does not count
    fake_gpio[1].IDR = 1u << 3;
    CHECK(!gpio_keep_high(pin) && fake_gpio[1].MODER == 0xFFFFFFFF && fake_gpio[1].ODR == 0);
}

template <typename Board>
static void test_remote(const char* board_name, int green_pin) {
    reset();
    Board board;
    board.start();
    check_pins(board_name, {
                               {'B', 2, IN, 0, false, 0, -1, 3},        // red button, normally closed contact
                               {'B', 1, IN, 0, false, 0, -1, 3},        // its normally open contact
                               {'C', 13, IN, 0, false, 0, -1, 3},       // PAUSE
                               {'B', 6, IN, 0, false, 0, -1, 3},        // on the dock
                               {'B', 0, IN},                            // charging
                               {'A', 3, OUT, 0, false, 0, 1},           // red, off
                               {'A', green_pin, OUT, 0, false, 0, 1},   // green
                               {'B', 14, OUT, 0, false, 0, 1},          // blue
                               {'A', 0, ALT, 6},                        // SPI3 SCK
                               {'B', 8, ALT, 6},                        // SPI3 MOSI
                               {'A', 5, OUT, 0, false, 0, 0},           // display chip select
                               {'B', 9, OUT, 0, false, 0, 1},           // DISP
                               {'B', 12, ALT, 7, true, 1},              // the dock's wire
                           });
    check_display(board_name);
    check_dock_port(board_name);
    CHECK(fake_rcc.APB7ENR == RCC_APB7ENR_SPI3EN);      // no LPUART1 on the remote

    // the inputs: button out (normally closed contact closed = low), PAUSE up, off the dock, not charging
    fake_gpio[1].IDR = 1u << 1 | 1u << 0;
    fake_gpio[2].IDR = 1u << 13;
    RemoteInputs in;
    in.now_ms = 5;
    board.read(in);
    CHECK(in.contact_a_closed && !in.contact_b_closed && !in.pause_button && !in.docked && !in.charging && in.cell_mv == 3000);
    fake_gpio[1].IDR = 1u << 2 | 1u << 6;               // button in, on the dock, charging
    fake_gpio[2].IDR = 0;                               // PAUSE down
    board.read(in);
    CHECK(!in.contact_a_closed && in.contact_b_closed && in.pause_button && in.docked && in.charging);
}

static void test_evb() {
    const char* board_name = "RemoteEvb";
    reset();
    RemoteEvb board;
    board.start();
    check_pins(board_name, {
                               {'A', 1, OUT, 0, false, 0, 1},           // LD1, off
                               {'C', 13, IN, 0, false, 2, -1, 3},       // B2, pulled down
                               {'B', 12, ALT, 7},                       // the console: USART1 TX
                               {'A', 8, ALT, 7},                        // USART1 RX
                               {'A', 13, ALT, 0, false, 1},             // the debugger's two
                               {'A', 14, ALT, 0, false, 2},
                           });
    CHECK(fake_rcc.APB7ENR == 0 && fake_rcc.APB2ENR == 0);      // neither the display's SPI nor a UART of ours (the console is ST's)
    fake_gpio[2].IDR = 1u << 13;                                // B2 is high when down
    RemoteInputs in;
    board.read(in);
    CHECK(in.pause_button && in.contact_a_closed && !in.contact_b_closed && !in.docked && in.cell_mv == 3900);
    board.light(Lights{.red = true});
    CHECK((fake_gpio[0].ODR >> 1 & 1) == 0);                    // lit when low
    board.light(Lights{});
    CHECK((fake_gpio[0].ODR >> 1 & 1) == 1);
}

// the dock's one wire: what is written goes out two bytes a poll, and its echo is not read as an answer
static void test_one_wire() {
    const char* board_name = "OneWire";
    reset();
    static constexpr UARTInit port{.port = UARTPort::USART_1, .baud = 2400, .one_wire = true};
    OneWire<port> wire;
    const uint8_t out[3] = {0x11, 0x22, 0x33};
    uint8_t byte = 0;
    wire.write(out, 3);
    wire.poll();
    CHECK(fake_uart[1].TDR == 0x22 && wire.echo == 2);
    wire.poll();
    CHECK(fake_uart[1].TDR == 0x33 && wire.echo == 3 && wire.waiting.empty());
    fake_uart[1].ISR &= ~USART_ISR_TXE_TXFNF;       // the fifo full: nothing is lost, it waits
    wire.write(out, 1);
    wire.poll();
    CHECK(wire.echo == 3 && !wire.waiting.empty());
    CHECK(!wire.read(byte));
    // (a variable does not behave as a fifo: three echoes and an answer cannot be played here)
    fake_uart[1].ISR = USART_ISR_FE;                // a framing error is cleared
    CHECK(!wire.read(byte) && fake_uart[1].ICR == USART_ISR_FE);

    // The same port with its interrupt, as the applications run it: what is written asks for the
    // interrupt, the handler sends as much as the fifo takes and stops asking when there is no more
    reset();
    static constexpr UARTInit fast{.port = UARTPort::USART_1, .baud = 115'200, .one_wire = true, .receive_interrupt = true};
    static OneWire<fast, 256> driven;
    uint8_t frame[69];
    for (std::size_t k = 0; k < sizeof frame; k++) frame[k] = static_cast<uint8_t>(k + 1);
    driven.write(frame, sizeof frame);
    CHECK((fake_uart[1].CR1 & USART_CR1_TXEIE_TXFNFIE) && fake_primask == 0 && driven.echo == 0);
    driven.poll();                                  // does nothing here
    CHECK(driven.echo == 0);
    for (int k = 1; k <= 8; k++) {
        driven.interrupt();
        CHECK(driven.echo == static_cast<uint32_t>(8 * k) && fake_uart[1].TDR == static_cast<uint32_t>(8 * k));
        CHECK(fake_uart[1].CR1 & USART_CR1_TXEIE_TXFNFIE);
        CHECK(!driven.idle());
    }
    driven.interrupt();                             // the last five
    CHECK(driven.echo == 69 && fake_uart[1].TDR == 69 && !(fake_uart[1].CR1 & USART_CR1_TXEIE_TXFNFIE));
    CHECK(!driven.idle());                          // still on the wire
    fake_uart[1].ISR |= USART_ISR_TC;
    CHECK(driven.idle());
    CHECK(!driven.read(byte));                      // nothing came in: the port is not read here, the queue is
}

int main() {
    test_controller<ControllerWba54>("ControllerWba54", 6);
    test_controller<ControllerModule>("ControllerModule", 4);
    test_remote<RemoteWba54>("RemoteWba54", 6);
    test_remote<RemoteModule>("RemoteModule", 4);
    test_evb();
    test_one_wire();
    test_keep_high();
    if (failures == 0) std::printf("boards: all passed\n");
    return failures != 0;
}
