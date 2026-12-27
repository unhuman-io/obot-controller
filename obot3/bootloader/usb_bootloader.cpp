#include "control/chrono_types.h"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "st_device.h"      // device header first: the device.* modules carry it in their global module fragment
import device.rcc_init;
import device.gpio_init;
import device.irq_init;
import device.flash;
import device.system;
import device.usb;
import usb.dfu;

// The USB bootloader of the obot_g474 motor boards, in the first 8K of the
// flash: the counterpart of bootloader.cpp, which is the one for CAN, with the
// same rules for who runs.
//
// Out of reset it starts the watchdog and hands over to the application at
// 0x08002000, before it sets up anything, unless
//   - the watchdog caused the reset: an application that stops ends up here
//   - the application asked for it: a software reset with 0xB007 in the first
//     word of the ram (system_reset_to_bootloader())
//   - there is no application
// Then it is a device that dfu-util loads (usb/usb_dfu.cppm). It leaves through
// a reset only, so the application always starts from the reset state.
//
// ST's bootloader in the system memory is still there, for this one to be
// replaced with: dfu-util -a0 -s 0x1FFF0000:8:leave -U /dev/null goes to it. So
// does a board that no host has configured for 10 s, as it would be if this
// did not work, and one whose watchdog bites in here. From there it is
//   dfu-util -a0 -s 0x08000000:leave -D obot3_usb_bootloader.bin
// An image with both in one file can be loaded that way too, see
// add_usb_bootloader() in obot3/CMakeLists.txt.

extern unsigned int _estack, _sidata, _sdata, _edata, __bss_start__, __bss_end__;
extern "C" void Reset_Handler();
[[noreturn]] void bootloader();

constexpr IRQInit irq_init{};   // no interrupts
__attribute__((section(".isr_vector"), used)) constinit const auto vector_table = []() consteval {
    auto table = get_vector_table<irq_init>(&_estack, Reset_Handler);
    table.vector[NonMaskableInt_IRQn + 15] = flash_ecc_interrupt;       // a load that lost its power, when it is looked at
    return table;
}();

constexpr uint32_t ram_base = 0x20000000, ram_end = 0x20020000;     // sram1, sram2 and the ccm sram behind them
constexpr uint32_t rom_base = 0x1FFF0000, rom_size = 28 * 1024;
// In the flag's place while this runs, and to have ST's bootloader at the next reset
constexpr uint32_t flag_running = 0xB0071, flag_rom = 0xB0072;

[[noreturn]] void jump(uint32_t stack, uint32_t entry) {
    __asm__ volatile("msr msp, %0\nbx %1" : : "r"(stack), "r"(entry));
    __builtin_unreachable();
}

// Nothing here may depend on .data or .bss: they are the application's until
// bootloader() is chosen
extern "C" void Reset_Handler() {
    const uint32_t reset_flags = RCC->CSR;
    RCC->CSR = reset_flags | RCC_CSR_RMVF;
    volatile uint32_t& flag = bootloader_flag();
    const uint32_t flag_value = flag;
    flag = 0;
    const bool watchdog = (reset_flags & (RCC_CSR_IWDGRSTF | RCC_CSR_WWDGRSTF)) != 0;
    const bool software = (reset_flags & RCC_CSR_SFTRSTF) != 0;
    constexpr uint32_t any_reset = RCC_CSR_LPWRRSTF | RCC_CSR_WWDGRSTF | RCC_CSR_IWDGRSTF | RCC_CSR_SFTRSTF |
                                   RCC_CSR_BORRSTF | RCC_CSR_PINRSTF | RCC_CSR_OBLRSTF;
    if ((reset_flags & any_reset) == 0) system_reset();     // a start by ST's bootloader is no reset: it is made one
    if ((software && flag_value == flag_rom) || (watchdog && flag_value == flag_running)) {
        RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
        (void)RCC->APB2ENR;                                 // until the clock is on
        SYSCFG->MEMRMP = 1;                                 // the system memory at address 0, where its vectors are looked for
        __asm__ volatile("dsb\nisb");
        const uint32_t* rom = reinterpret_cast<const uint32_t*>(rom_base);
        jump(rom[0], rom[1]);
    }

    watchdog_start();
    const uint32_t* application = reinterpret_cast<const uint32_t*>(application_address);
    const uint32_t stack = application[0], entry = application[1];
    const bool application_valid = stack > ram_base && stack <= ram_end && (stack & 3) == 0 &&
                                   entry >= application_address && entry < flash_end() && (entry & 1) == 1;
    const bool requested = software && flag_value == bootloader_flag_value();
    if (application_valid && !requested && !watchdog) {
        SCB->VTOR = application_address;        // its own handlers from its first instruction on
        __asm__ volatile("dsb\nisb");
        jump(stack, entry);
    }

    flag = flag_running;
    unsigned int* source = &_sidata;
    for (unsigned int* p = &_sdata; p < &_edata;) *p++ = *source++;
    for (unsigned int* p = &__bss_start__; p < &__bss_end__;) *p++ = 0;
    bootloader();
}

constexpr auto rcc_clock_init = RCCClockInit{};     // 170 MHz from the 24 MHz crystal
constexpr auto rcc_init = RCCInit{
    .gpioc = RCCEnable::ENABLED,
    .gpiob = RCCEnable::ENABLED,
    .gpioa = RCCEnable::ENABLED,
    .usb = RCCEnable::ENABLED,
    .crs = RCCEnable::ENABLED};

constexpr auto gpio_init = []() consteval {
    GPIOInit init = get_default_gpio_init();
    init.b[8].mode = GPIOMode::OUTPUT;
    init.b[8].function = "led b";
    init.c[13].mode = GPIOMode::OUTPUT;
    init.c[13].bsrr = GPIOSet::RESET;
    init.c[13].function = "drv enable";             // the motor is off
    return init;
}();

// The processor's part of the DFU device
struct Flash {
    static constexpr uint32_t word_size = 8;
    static uint32_t base() { return flash_base; }
    static uint32_t end() { return flash_end(); }
    static uint32_t application_address() { return ::application_address; }
    static uint32_t page_size() { return flash_page_size(); }
    static uint32_t rom() { return rom_base; }
    static uint32_t rom_end() { return rom_base + rom_size; }
    static const uint8_t* at(uint32_t address) { return reinterpret_cast<const uint8_t*>(address); }
    static uint32_t erase_page(uint32_t address) { return flash_erase_page(address); }       // 22 ms
    static uint32_t program(uint32_t address, const uint8_t* bytes) {                        // 85 us
        uint32_t words[2];
        std::memcpy(words, bytes, sizeof(words));
        return flash_program(address, words[0], words[1]);
    }
    static void kick() { watchdog_kick(); }
};

char serial[13];
constexpr DFUStrings strings = {"Unhuman Inc.", "obot3 bootloader", serial, OBOT3_VERSION};
constinit DFUDevice<USBPort, Flash> dfu(strings);

[[noreturn]] void bootloader() {
    // The cycle counter is the clock here. Nothing else turns it on, and a debugger
    // or the application before a reset is not always there to have done it
    CoreDebug->DEMCR = CoreDebug->DEMCR | CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL = DWT->CTRL | DWT_CTRL_CYCCNTENA_Msk;
    device_rcc_clock_config<rcc_clock_init>();
    device_rcc_config<rcc_init>();
    device_pin_config<gpio_init>();
    system_serial_number(serial);
    flash_unlock();

    constexpr uint32_t ms = rcc_clock_init.cpu_frequency_hz / 1000;
    const auto wait = [](uint32_t cycles) {
        for (const uint32_t start = DWT->CYCCNT; DWT->CYCCNT - start < cycles;) watchdog_kick();
    };
    USBPort::start();
    dfu.reset();
    wait(10 * ms);                  // off the bus for long enough to be seen
    USBPort::connect();

    uint32_t tick = DWT->CYCCNT, ticks = 0, leaving = 0;
    bool was_configured = false;
    while (true) {
        watchdog_kick();
        USBPort::interrupt(dfu);    // there are no interrupts: this takes what has happened
        dfu.work();
        was_configured = was_configured || dfu.configured();
        if (DWT->CYCCNT - tick < 100 * ms) continue;
        tick += 100 * ms;
        ticks++;
        if (ticks & 2) gpio_set(gpio_port<'B'>(), 8);       // blue led, 2.5 Hz
        else gpio_clear(gpio_port<'B'>(), 8);

        leaving = dfu.leaving() ? leaving + 1 : 0;          // a tick for the host to ask for the status once more
        const bool to_rom = !was_configured && ticks > 100;
        if (leaving < 2 && !to_rom) continue;
        USBPort::disconnect();
        wait(10 * ms);
        flash_lock();
        bootloader_flag() = to_rom || dfu.leave_address() == rom_base ? flag_rom : 0;
        system_reset();
    }
}
