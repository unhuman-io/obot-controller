#pragma once
// The boards the power board's radio program runs on, as classes. The board
// that is built is the base, and what differs on another is all its class says:
//
//   ControllerWba54    power board rev B, STM32WBA54CGU6           obot-cad electronics/controller/chip
//   ControllerModule   the same circuit with the STM32WBA5MMG module (rev A, not built): the green light's pin
//
// The build chooses: POWER_RADIO_BOARD (../wba/wba.cmake). A board is its
// nets by pin, one table of what every pin is (controller_pins, worked out
// when the firmware is compiled, as the other obot3 boards have theirs), and
// the ports on them. Functions of the base take "this auto& self": the pins
// they use are those of the class the build chose, so ControllerModule only
// has to name its pin, and the table follows.
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include "port.h"
#include "../wba/display.h"
import power.logic;
import power.queue;
import power.wba_gpio;
import power.wba_uart;

// Every pin of the board that is `Board`
template <typename Board>
consteval GPIOInit controller_pins() {
    GPIOInit init{};
    // what switches: all off, and the bus held off, from the first moment
    gpio_use(init, Board::bus_kill, {.net = "BUS_KILL", .mode = GPIOMode::OUTPUT, .otype = GPIOOType::OPEN_DRAIN, .bsrr = GPIOSet::RESET});
    gpio_use(init, Board::converter_12v, {.net = "DCDC_ON", .mode = GPIOMode::OUTPUT, .bsrr = GPIOSet::RESET});
    gpio_use(init, Board::converter_5v, {.net = "V5_ON", .mode = GPIOMode::OUTPUT, .bsrr = GPIOSet::RESET});
    // the main controller: not held in reset, and to start its program, not its boot loader
    gpio_use(init, Board::main_reset, {.net = "G5_RST", .mode = GPIOMode::OUTPUT, .otype = GPIOOType::OPEN_DRAIN, .bsrr = GPIOSet::SET});
    gpio_use(init, Board::main_boot, {.net = "G5_BOOT", .mode = GPIOMode::OUTPUT, .bsrr = GPIOSet::RESET});
    gpio_use(init, Board::link_out, {.net = "LINK_WTX", .function = "lpuart1 tx", .mode = GPIOMode::ALTERNATE, .af = GPIOAF::AF8});
    gpio_use(init, Board::link_in, {.net = "LINK_WRX", .function = "lpuart1 rx", .mode = GPIOMode::ALTERNATE, .af = GPIOAF::AF8});
    // buttons, pulled up on the board
    gpio_use(init, Board::power_button, {.net = "PWR_BTN", .mode = GPIOMode::INPUT, .wake = GPIOWake::BOTH});
    gpio_use(init, Board::pair_button, {.net = "PAIR_BTN", .mode = GPIOMode::INPUT});
    // lights, off
    gpio_use(init, Board::red, {.net = "LED_R", .mode = GPIOMode::OUTPUT, .bsrr = GPIOSet::SET});
    gpio_use(init, Board::green, {.net = "LED_G", .mode = GPIOMode::OUTPUT, .bsrr = GPIOSet::SET});
    gpio_use(init, Board::blue, {.net = "LED_B", .mode = GPIOMode::OUTPUT, .bsrr = GPIOSet::SET});
    // the display
    gpio_use(init, Board::lcd_clock, {.net = "LCD_SCK", .function = "spi3 sck", .mode = GPIOMode::ALTERNATE, .af = GPIOAF::AF6});
    gpio_use(init, Board::lcd_data, {.net = "LCD_MOSI", .function = "spi3 mosi", .mode = GPIOMode::ALTERNATE, .af = GPIOAF::AF6});
    gpio_use(init, Board::lcd_select, {.net = "LCD_CS", .mode = GPIOMode::OUTPUT, .bsrr = GPIOSet::RESET});
    gpio_use(init, Board::lcd_on, {.net = "LCD_DISP", .mode = GPIOMode::OUTPUT, .bsrr = GPIOSet::RESET});
    // the dock's data contact: one wire for both directions, only ever pulled low
    gpio_use(init, Board::dock_data, {.net = "DOCK_DATA", .function = "usart1 tx", .mode = GPIOMode::ALTERNATE, .otype = GPIOOType::OPEN_DRAIN, .pullupd = GPIOPullUpD::PULL_UP, .af = GPIOAF::AF7});
    gpio_use(init, Board::battery, {.net = "VBAT_SNS", .function = "adc4 in8"});
    return init;
}

// ---- power board rev B: STM32WBA54CGU6 -----------------------------------------------------------
// From obot-cad electronics/controller/design.py (PORTS) with OBOT_RADIO=chip.
struct ControllerWba54 {
    static constexpr const char* name = "power board rev B (STM32WBA54)";
    static constexpr Pin power_button{'C', 13};     // low = down
    static constexpr Pin pair_button{'B', 13};      // low = down; held: forget the remote
    static constexpr Pin converter_12v{'B', 2};     // DCDC_ON
    static constexpr Pin converter_5v{'B', 15};     // V5_ON: the main controller's supply too
    static constexpr Pin bus_kill{'B', 0};          // open drain: low = the bus eFuse's enable held low
    static constexpr Pin main_reset{'A', 8};        // open drain: low = the main controller in reset
    static constexpr Pin main_boot{'A', 9};         // high at its reset = its boot loader
    static constexpr Pin red{'A', 3}, green{'A', 6}, blue{'B', 14};     // lit when low
    static constexpr Pin lcd_select{'A', 5}, lcd_on{'B', 9};
    // where the processor has the function, and the board therefore the net
    static constexpr Pin lcd_clock{'A', 0}, lcd_data{'B', 8};           // SPI3
    static constexpr Pin link_out{'B', 5}, link_in{'A', 10};            // LPUART1; the input is pulled down on the board while the main controller is off
    static constexpr Pin dock_data{'B', 12};                            // USART1's TX pin
    static constexpr Pin battery{'A', 1};                               // ADC4 channel 8, behind 2.2 M / 100 k

    static constexpr UARTInit link{.port = UARTPort::LPUART_1, .baud = 115'200, .receive_interrupt = true};      // to the main controller
    // (115200 baud, with its interrupt: the dock also carries the remote's program to its bootloader)
    static constexpr UARTInit dock_port{.port = UARTPort::USART_1, .baud = 115'200, .one_wire = true, .receive_interrupt = true};

    Display display;
    ByteQueue<256> link_received;
    OneWire<dock_port, 256> dock_wire;

    void start(this auto& self) {
        device_pin_config<controller_pins<std::remove_cvref_t<decltype(self)>>()>();
        device_uart_config<link>();
        device_uart_config<dock_port>();
        self.display.start(self.lcd_select, self.lcd_on);
    }

    // the link's interrupt (the application has the handler): the main controller's bytes as they come
    void link_interrupt() {
        uint8_t byte;
        while (uart_read<link>(byte)) link_received.put(byte);
    }
    bool link_read(uint8_t& byte) { return link_received.get(byte); }
    void link_write(const uint8_t* data, std::size_t length) { uart_write<link>(data, length); }
    void link_flush() { uart_flush<link>(); }

    void light(this auto& self, const Lights& lights) {
        self.red.write(!lights.red);
        self.green.write(!lights.green);
        self.blue.write(!lights.blue);
    }

    // V / 100, from the millivolts at the ADC pin behind 2.2 M / 100 k
    uint16_t battery_cv() const { return static_cast<uint16_t>(static_cast<uint32_t>(port_adc_mv()) * 23 / 10); }
};

// ---- the same circuit with the STM32WBA5MMG module (rev A, not built) ----------------------------
struct ControllerModule : ControllerWba54 {
    static constexpr const char* name = "power board rev A (STM32WBA5MMG)";
    static constexpr Pin green{'A', 4};             // the chip's package does not have PA4: there it is PA6
};
