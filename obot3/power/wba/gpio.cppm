module;
#include <cstddef>
#include <cstdint>
#include "stm32wbaxx.h"

export module power.wba_gpio;

export {
// The pins of an STM32WBA5x, in the manner of motorlib's device.gpio_init: a
// board says in one constant table what every pin is, the registers are
// worked out from it when the firmware is compiled, and device_pin_config()
// writes them. Here by ST's register header, which the radio firmware has
// anyway (ST's Bluetooth LE code is built on it), and with one thing more in
// the table: a pin can be a wake-up line (EXTI). (This belongs in
// motorlib/device once a board outside obot3/power uses the processor.)

enum class GPIOMode : unsigned int {
    INPUT     = 0,
    OUTPUT    = 1,
    ALTERNATE = 2,
    ANALOG    = 3,
};

enum class GPIOOType : unsigned int {
    PUSH_PULL  = 0,
    OPEN_DRAIN = 1,
};

enum class GPIOSpeed : unsigned int {
    LOW       = 0,
    MEDIUM    = 1,
    HIGH      = 2,
    VERY_HIGH = 3,
};

enum class GPIOPullUpD : unsigned int {
    NO_PULL   = 0,
    PULL_UP   = 1,
    PULL_DOWN = 2,
};

enum class GPIOSet : unsigned int {
    NO_SET = 0,
    RESET  = 1,
    SET    = 2,
};

enum class GPIOAF : unsigned int {
    AF0  = 0,
    AF1  = 1,
    AF2  = 2,
    AF3  = 3,
    AF4  = 4,
    AF5  = 5,
    AF6  = 6,
    AF7  = 7,
    AF8  = 8,
    AF9  = 9,
    AF10 = 10,
    AF11 = 11,
    AF12 = 12,
    AF13 = 13,
    AF14 = 14,
    AF15 = 15,
};

// An input whose edges interrupt, and so wake the processor from Stop mode:
// EXTI line n for pin n of whichever port. One pin for each number.
enum class GPIOWake : unsigned int {
    NONE    = 0,
    RISING  = 1,
    FALLING = 2,
    BOTH    = 3,
};

// Fixed-capacity label held by value so that GPIOInit remains usable as a
// template argument (as motorlib's)
struct GPIOLabel {
    static constexpr std::size_t capacity = 24;
    char text[capacity] = {};
    constexpr GPIOLabel() = default;
    template <std::size_t N>
    consteval GPIOLabel(const char (&s)[N]) {
        static_assert(N <= capacity, "GPIO label too long");
        for (std::size_t i = 0; i < N; i++) text[i] = s[i];
    }
    constexpr const char* c_str() const { return text; }
};

struct GPIOPinInit {
    GPIOLabel net{};
    GPIOLabel function{};
    GPIOMode mode = GPIOMode::ANALOG;
    GPIOOType otype = GPIOOType::PUSH_PULL;
    GPIOSpeed speed = GPIOSpeed::LOW;
    GPIOPullUpD pullupd = GPIOPullUpD::NO_PULL;
    GPIOSet bsrr = GPIOSet::NO_SET;         // an output's level from the start
    GPIOAF af = GPIOAF::AF0;
    GPIOWake wake = GPIOWake::NONE;
    bool used = false;                      // set by gpio_use()
};

// Ports A, B and C: all there is but PH3, the boot pin. A pin the table does
// not name is analog, which draws nothing whatever is on it; that includes
// the two of the debugger (PA13, PA14) unless gpio_use_debugger() names them.
struct GPIOInit {
    GPIOPinInit a[16], b[16], c[16];
};

// A pin by port letter and number, as a board names its nets
struct Pin {
    char port;
    uint8_t number;

    GPIO_TypeDef* regs() const { return port == 'A' ? GPIOA : port == 'B' ? GPIOB
                                                                          : GPIOC; }
    // Atomic: no read of the port
    void write(bool high) const { regs()->BSRR = 1u << (high ? number : number + 16); }
    bool read() const { return (regs()->IDR >> number & 1) != 0; }
};

// An output that was high before the processor was reset, on a net with a
// capacitor that holds the level for a while (the power board's 12 V
// converter: ../radio/board.h): taken up again without a low moment. Out of
// reset a pin is analog, its input switched off, so it is made an input to be
// read; read high, the level is written first and the pin made an output
// after. True: it was high and is driven high now. False: it is as it was
// found. A pin that is an output already (the bootloader has been here before
// the application) is read as it is. To be called before the table is
// written, whose entry for the pin has to leave the level alone (NO_SET).
inline bool gpio_keep_high(Pin pin) {
    RCC->AHB2ENR = RCC->AHB2ENR | RCC_AHB2ENR_GPIOAEN | RCC_AHB2ENR_GPIOBEN | RCC_AHB2ENR_GPIOCEN;
    (void)RCC->AHB2ENR;
    GPIO_TypeDef* const regs = pin.regs();
    const uint32_t field = 3u << 2 * pin.number;
    const bool analog = (regs->MODER & field) == field;
    if (analog) regs->MODER = regs->MODER & ~field;
    bool high = false;
    for (int k = 0; k < 4; k++) high = pin.read();      // (the input takes two clock periods to show the pin)
    if (high) {
        pin.write(true);
        regs->MODER = (regs->MODER & ~field) | 1u << 2 * pin.number;
    } else if (analog) {
        regs->MODER = regs->MODER | field;
    }
    return high;
}

// What stops the build when a table is wrong: not constant expressions, so a
// call while a table is worked out is an error that names the function.
void gpio_error_no_such_pin();
void gpio_error_two_nets_on_one_pin();
void gpio_error_two_wake_up_pins_with_the_same_number();

// The table's entry for a pin. Naming a pin twice, or one the processor does
// not have, stops the build: a board derived from another may move a net onto
// a pin that is taken.
consteval void gpio_use(GPIOInit& init, Pin pin, GPIOPinInit what) {
    if (pin.number > 15 || pin.port < 'A' || pin.port > 'C' || (pin.port == 'C' && pin.number < 13)) gpio_error_no_such_pin();
    GPIOPinInit& entry = (pin.port == 'A' ? init.a : pin.port == 'B' ? init.b
                                                                     : init.c)[pin.number];
    if (entry.used) gpio_error_two_nets_on_one_pin();
    entry = what;
    entry.used = true;
}

// The debugger's two pins as they are after reset, for a board on the bench.
// (Without them a probe still gets in with the reset line: "connect under reset".)
consteval void gpio_use_debugger(GPIOInit& init) {
    gpio_use(init, {'A', 13}, {.net = "SWDIO", .function = "debug", .mode = GPIOMode::ALTERNATE, .speed = GPIOSpeed::VERY_HIGH, .pullupd = GPIOPullUpD::PULL_UP});
    gpio_use(init, {'A', 14}, {.net = "SWCLK", .function = "debug", .mode = GPIOMode::ALTERNATE, .pullupd = GPIOPullUpD::PULL_DOWN});
}

struct GPIORegsInit {
    struct Regs {
        uint32_t moder;
        uint32_t otyper;
        uint32_t ospeedr;
        uint32_t pupdr;
        uint32_t bsrr;
        uint32_t afr[2];
    } a, b, c;
    uint32_t wake_rising, wake_falling;     // EXTI RTSR1, FTSR1: lines 0 to 15
    uint32_t wake_port[4];                  // EXTI EXTICR: a byte for each line, 0 = port A
};

consteval GPIORegsInit::Regs get_gpio_regs_init(const GPIOPinInit (&g)[16]) {
    GPIORegsInit::Regs init{};
    for (int i = 0; i < 16; i++) {
        init.moder |= static_cast<uint32_t>(g[i].mode) << 2 * i;
        init.otyper |= static_cast<uint32_t>(g[i].otype) << i;
        init.ospeedr |= static_cast<uint32_t>(g[i].speed) << 2 * i;
        init.pupdr |= static_cast<uint32_t>(g[i].pullupd) << 2 * i;
        init.afr[i / 8] |= static_cast<uint32_t>(g[i].af) << 4 * (i % 8);
        if (g[i].bsrr == GPIOSet::SET) init.bsrr |= 1u << i;
        if (g[i].bsrr == GPIOSet::RESET) init.bsrr |= 1u << (16 + i);
    }
    return init;
}

consteval GPIORegsInit get_gpio_regs_init(const GPIOInit& g) {
    GPIORegsInit init{};
    init.a = get_gpio_regs_init(g.a);
    init.b = get_gpio_regs_init(g.b);
    init.c = get_gpio_regs_init(g.c);
    const GPIOPinInit(*const ports[3])[16] = {&g.a, &g.b, &g.c};
    for (unsigned port = 0; port < 3; port++) {
        for (unsigned i = 0; i < 16; i++) {
            const GPIOWake wake = (*ports[port])[i].wake;
            if (wake == GPIOWake::NONE) continue;
            if ((init.wake_rising | init.wake_falling) & 1u << i) gpio_error_two_wake_up_pins_with_the_same_number();
            if (static_cast<unsigned>(wake) & 1) init.wake_rising |= 1u << i;
            if (static_cast<unsigned>(wake) & 2) init.wake_falling |= 1u << i;
            init.wake_port[i / 4] |= port << 8 * (i % 4);
        }
    }
    return init;
}

// The interrupt priority of the wake-up lines: below everything of the radio's
inline constexpr uint32_t gpio_wake_priority = 14;

// The interrupt of wake-up line `line` on or off
// (not inline: ST's header has the interrupt controller's functions for one file at a time)
void gpio_wake_interrupt(int line, bool on) {
    const IRQn_Type irq = static_cast<IRQn_Type>(EXTI0_IRQn + line);
    if (on) {
        NVIC_SetPriority(irq, gpio_wake_priority);
        NVIC_EnableIRQ(irq);
    } else {
        NVIC_DisableIRQ(irq);
    }
}

// `pins`: the pins of the port that exist, a bit each. Levels before modes, so
// that an output starts at its level, and the mode last.
inline void init_gpio_regs(GPIO_TypeDef* regs, const GPIORegsInit::Regs& g, uint32_t pins) {
    uint32_t pairs = 0;
    for (int i = 0; i < 16; i++) {
        if (pins & 1u << i) pairs |= 3u << 2 * i;
    }
    regs->BSRR = g.bsrr;
    regs->OTYPER = (regs->OTYPER & ~pins) | (g.otyper & pins);
    regs->OSPEEDR = (regs->OSPEEDR & ~pairs) | (g.ospeedr & pairs);
    regs->PUPDR = (regs->PUPDR & ~pairs) | (g.pupdr & pairs);
    for (int half = 0; half < 2; half++) {
        uint32_t fours = 0;
        for (int i = 0; i < 8; i++) {
            if (pins & 1u << (8 * half + i)) fours |= 0xFu << 4 * i;
        }
        regs->AFR[half] = (regs->AFR[half] & ~fours) | (g.afr[half] & fours);
    }
    regs->MODER = (regs->MODER & ~pairs) | (g.moder & pairs);
}

// Every pin as the table says, and the wake-up lines. Each line's interrupt
// (EXTI0_IRQHandler to EXTI15_IRQHandler) has to clear what is pending in
// EXTI->RPR1 and FPR1; the radio firmware's are in port.c.
template <GPIOInit gpio_init>
inline void device_pin_config() {
    static constexpr GPIORegsInit g = get_gpio_regs_init(gpio_init);
    RCC->AHB2ENR = RCC->AHB2ENR | RCC_AHB2ENR_GPIOAEN | RCC_AHB2ENR_GPIOBEN | RCC_AHB2ENR_GPIOCEN;
    (void)RCC->AHB2ENR;         // a moment before the first access, as ST's code leaves one
    init_gpio_regs(GPIOA, g.a, 0xFFFF);
    init_gpio_regs(GPIOB, g.b, 0xFFFF);
    init_gpio_regs(GPIOC, g.c, 0xE000);         // PC13, and PC14 / PC15, which are the 32 kHz crystal's whatever is written here

    constexpr uint32_t lines = g.wake_rising | g.wake_falling;
    EXTI->IMR1 = EXTI->IMR1 & ~0xFFFFu;         // (the lines above 15 are the processor's own: not ours)
    for (int k = 0; k < 4; k++) EXTI->EXTICR[k] = g.wake_port[k];
    EXTI->RTSR1 = (EXTI->RTSR1 & ~0xFFFFu) | g.wake_rising;
    EXTI->FTSR1 = (EXTI->FTSR1 & ~0xFFFFu) | g.wake_falling;
    EXTI->RPR1 = 0xFFFF;
    EXTI->FPR1 = 0xFFFF;
    EXTI->IMR1 = EXTI->IMR1 | lines;
    for (int i = 0; i < 16; i++) gpio_wake_interrupt(i, (lines & 1u << i) != 0);
}
}
