#pragma once
// The boards the power board's radio program runs on, as classes. The board
// that is built is the base, and what differs on another is all its class says:
//
//   ControllerWba54    power board rev B, STM32WBA54CGU6           obot-cad electronics/controller/chip
//   ControllerModule   the same circuit with the STM32WBA5MMG module (rev A, not built): the green light's pin
//
// The build chooses: POWER_RADIO_BOARD (../wba/wba.cmake). Functions of the
// base take "this auto& self": the pins they use are those of the class the
// build chose, so ControllerModule only has to name its pin.
#include "../wba/display.h"
#include "../wba/pin.h"
#include "port.h"
import power.logic;

// ---- power board rev B: STM32WBA54CGU6 -----------------------------------------------------------
// From obot-cad electronics/controller/design.py (PORTS) with OBOT_RADIO=chip. Fixed in
// ../wba/port.c: PA0 / PB8 SPI3 to the display, PA1 the battery through 2.2 M / 100 k (ADC4
// channel 8), PB5 / PA10 LPUART1 to the main controller, PB12 USART1 on one wire to the dock's
// data contact.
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

    Display display;

    void start(this auto& self) {
        self.bus_kill.output(false, true);      // the bus held off
        self.converter_12v.output(false);       // converters off
        self.converter_5v.output(false);
        self.main_reset.output(true, true);     // the main controller not held in reset
        self.main_boot.output(false);           // and to start its program, not its boot loader
        self.red.output(true);                  // lights off
        self.green.output(true);
        self.blue.output(true);
        self.power_button.wake();               // pulled up on the board
        self.pair_button.input();               // pulled up on the board
        port_link_init();
        port_dock_init();
        self.display.start(self.lcd_select.port, self.lcd_select.number, self.lcd_on.port, self.lcd_on.number);
    }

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
