// The bootloader of the radio processors (STM32WBA54, STM32WBA5MMG): the
// power board's, the remote's, and the remote's program on ST's card. It is
// the first 16 K of the flash and loads what is behind it with the protocol
// of obot3/bootloader/bootloader_protocol.h, in its serial form, on the port
// that the board has for it:
//
//   power board     the UART to the main controller (LPUART1, 115200). The main controller's
//                   application passes the requests on from the can bus (route 1).
//   remote          the dock's data contact (USART1, one wire). The power board's radio
//                   application passes them on from the main controller (route 2).
//   ST's card       USART1 at the debug connector, the STLINK's serial port: straight from a PC.
//
// Nothing of ST's is in it, and no radio: pins, UART and flash by their
// registers (../wba), on the 16 MHz the processor starts with.
//
// Out of reset it hands over to the application at 0x08004000, before it sets
// up anything, unless
//   - the application asked for it: a software reset with 0xB007 in the first
//     word of the RAM (port_enter_bootloader(), which an ENTER request leads to)
//   - a watchdog caused the reset: an application that starts one and then
//     stops ends up here (this bootloader does not start one itself)
//   - there is no application: its vector table has no stack in the RAM or no
//     entry point in the flash, which is what an erased or half loaded flash
//     looks like
// It leaves through a reset only (the RESET request), so the application
// always starts from the reset state.
//
// The pins are the board's own table, as its application sets them: the bus
// held off, lights off. On the power board the two converters are switched ON:
// they are the main controller's supply, and without the main controller
// nothing reaches this processor. The blue light (LD1 on ST's card) blinks
// twice a second.
//
// One thing is done on the power board before all of the above, on every
// start, the way to the application included: if the 12 V converter's enable
// line is still high (a capacitor holds it through a reset for 0.14 s at
// least, see ../radio/board.h), the pin drives it high again. So a reset of
// this processor, and the reset that ends a load, does not take the
// computer's supply away; the application finds the pin driven and goes on
// from there. After a power-on the line is low and nothing is driven.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include "stm32wbaxx.h"
#include "../../bootloader/bootloader_load.h"
#include "../../bootloader/bootloader_serial.h"
#ifdef POWER_REMOTE_BOARD
#include "../remote/board.h"
using BootBoard = POWER_REMOTE_BOARD;
#else
#include "../radio/board.h"
using BootBoard = POWER_RADIO_BOARD;
#endif
import power.queue;
import power.wba_flash;
import power.wba_gpio;
import power.wba_uart;

extern unsigned int _estack, _sidata, _sdata, _edata, __bss_start__, __bss_end__;
extern void (*__init_array_start[])(), (*__init_array_end[])();
extern "C" volatile uint32_t _bootloader_flag;
extern "C" void Reset_Handler();
[[noreturn]] static void bootloader();

inline constexpr uint32_t application_address = 0x08004000;
inline constexpr uint32_t bootloader_flag_value = 0xB007;
inline constexpr uint32_t ram_base = 0x20000000, ram_end = 0x20020000;

// An exception here has nothing to return to
extern "C" [[noreturn]] void boot_stop() {
    while (true) {}
}
struct VectorTable {
    unsigned int* stack;
    void (*handler[15])();
};
__attribute__((section(".isr_vector"), used)) constinit const VectorTable vector_table = {
    &_estack,
    {Reset_Handler, boot_stop, boot_stop, boot_stop, boot_stop, boot_stop, boot_stop, nullptr,
     nullptr, nullptr, boot_stop, boot_stop, nullptr, boot_stop, boot_stop}};

// Nothing here may depend on .data or .bss: they are the application's until
// bootloader() is chosen
extern "C" void Reset_Handler() {
#ifndef POWER_REMOTE_BOARD
    gpio_keep_high(BootBoard::converter_12v);       // first: the line is running down
#endif
    const uint32_t reset_flags = RCC->CSR;
    RCC->CSR = reset_flags | RCC_CSR_RMVF;
    const bool requested = (reset_flags & RCC_CSR_SFTRSTF) && _bootloader_flag == bootloader_flag_value;
    _bootloader_flag = 0;
    const uint32_t* application = reinterpret_cast<const uint32_t*>(application_address);
    const uint32_t stack = application[0], entry = application[1];
    const bool application_valid = stack > ram_base && stack <= ram_end && (stack & 3) == 0 &&
                                   entry >= application_address && entry < flash_end() && (entry & 1) == 1;
    if (application_valid && !requested && !(reset_flags & (RCC_CSR_IWDGRSTF | RCC_CSR_WWDGRSTF))) {
        __asm__ volatile("msr msp, %0\nbx %1" : : "r"(stack), "r"(entry));
    }

    unsigned int* source = &_sidata;
    for (unsigned int* p = &_sdata; p < &_edata;) *p++ = *source++;
    for (unsigned int* p = &__bss_start__; p < &__bss_end__;) *p++ = 0;
    for (auto* constructor = __init_array_start; constructor < __init_array_end; constructor++) (*constructor)();
    bootloader();
}

// ---- the board ---------------------------------------------------------------------------
#ifdef POWER_REMOTE_BOARD
template <typename B>
concept StCard = requires { B::console_out; };

template <typename B>
consteval GPIOInit boot_pins() {
    if constexpr (StCard<B>) {
        return B::pins();
    } else {
        return remote_pins<B>();
    }
}
template <typename B>
consteval UARTInit boot_port() {
    if constexpr (StCard<B>) {
        return {.port = UARTPort::USART_1, .baud = 115'200};      // the debug connector's serial port
    } else {
        return {.port = B::dock_port.port, .baud = B::dock_port.baud, .one_wire = true};
    }
}
template <typename B>
consteval Pin boot_light() {
    if constexpr (StCard<B>) {
        return B::led;
    } else {
        return B::blue;
    }
}
#else
consteval GPIOPinInit& pin_of(GPIOInit& init, Pin pin) {
    return pin.port == 'A' ? init.a[pin.number] : pin.port == 'B' ? init.b[pin.number]
                                                                  : init.c[pin.number];
}
template <typename B>
consteval GPIOInit boot_pins() {
    GPIOInit init = controller_pins<B>();
    // the main controller's supply: it is what passes the requests on. (The 5 V converter's pin is
    // open drain and let go in the board's table: it follows the 12 V converter.)
    pin_of(init, B::converter_12v).bsrr = GPIOSet::SET;
    return init;
}
template <typename B>
consteval UARTInit boot_port() {
    return {.port = B::link.port, .baud = B::link.baud};        // polled here: no interrupt
}
template <typename B>
consteval Pin boot_light() {
    return B::blue;
}
#endif

inline constexpr GPIOInit pins = boot_pins<BootBoard>();
inline constexpr UARTInit port = boot_port<BootBoard>();
inline constexpr Pin light = boot_light<BootBoard>();

// ---- the flash, for bootloader_load.h ----------------------------------------------------
struct Flash {
    static constexpr uint32_t word_size = flash_word_size;
    static uint32_t base() { return flash_base; }
    static uint32_t end() { return flash_end(); }
    static uint32_t application_address() { return ::application_address; }
    static uint32_t page_size() { return flash_page_size; }
    static const uint8_t* at(uint32_t address) { return reinterpret_cast<const uint8_t*>(address); }
    static uint32_t erase_page(uint32_t address) { return flash_erase_page(address); }
    static uint32_t program(uint32_t address, const uint8_t* bytes) { return flash_program_word(address, bytes); }
    static uint32_t crc32(uint32_t address, uint32_t length) { return bootloader_crc32(at(address), length); }
    static void kick() {}
};

// ---- the port ----------------------------------------------------------------------------
// On one wire what is sent comes back in: OneWire leaves it out of what is read.
static OneWire<port, 128> wire;

static bool port_read(uint8_t& byte) {
    if constexpr (port.one_wire) {
        wire.poll();
        return wire.read(byte);
    } else {
        return uart_read<port>(byte);
    }
}
static void port_write(const uint8_t* data, std::size_t length) {
    if constexpr (port.one_wire) {
        wire.write(data, length);
    } else {
        uart_write<port>(data, length);
    }
}
static bool port_idle() {
    USART_TypeDef* const regs = uart_regs<port>();
    return wire.waiting.empty() && (regs->ISR & USART_ISR_TC);
}

// Time: the processor's 24 bit counter, counting down at 16 MHz and starting again every second
inline constexpr uint32_t ticks_per_ms = 16'000;
static uint32_t ticks_since(uint32_t then) { return (then - SysTick->VAL) & 0xFFFFFF; }

[[noreturn]] static void bootloader() {
    device_pin_config<pins>();
    device_uart_config<port>();
    SysTick->LOAD = 0xFFFFFF;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
    flash_unlock();

    static BootloaderSerialReceiver receiver;
    bool reset_request = false;
    uint32_t byte_time = SysTick->VAL, reset_time = 0;
    while (true) {
        light.write(SysTick->VAL & 1u << 22);       // changes every quarter of a second

        uint8_t byte;
        if (port_read(byte)) {
            byte_time = SysTick->VAL;
            if (receiver.put(byte) && receiver.kind() == BOOTLOADER_SERIAL_REQUEST) {
                BootloaderRequest request;
                if (bootloader_request_from(receiver.payload(), receiver.length(), request)) {
                    BootloaderReply reply{};
                    reply.command = request.command | BOOTLOADER_REPLY;
                    reply.sequence = request.sequence;
                    if (bootloader_load<Flash>(request, reply)) reset_request = true;
                    uint8_t frame[bootloader_serial_max];
                    port_write(frame, bootloader_serial_frame(BOOTLOADER_SERIAL_REPLY, reinterpret_cast<const uint8_t*>(&reply),
                                                              bootloader_reply_size(reply.length), frame));
                    // what came in while the flash was busy is in pieces (the other end's own reports): dropped
                    if constexpr (!port.one_wire) {
                        while (uart_read<port>(byte)) {}
                    }
                    byte_time = SysTick->VAL;
                }
            }
        } else if (receiver.count != 0 && ticks_since(byte_time) > 5 * ticks_per_ms) {
            receiver.count = 0;     // a frame's bytes follow each other: this was half of one
        }

        if (!reset_request) {
            reset_time = SysTick->VAL;
        } else if (port_idle() || ticks_since(reset_time) > 100 * ticks_per_ms) {      // the reply is out
            flash_lock();
            NVIC_SystemReset();
        }
    }
}
