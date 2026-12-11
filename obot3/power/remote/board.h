#pragma once
// The boards the remote's program runs on, as classes. The board that is
// built is the base, and what differs on another is all its class says:
//
//   RemoteWba54    e-stop remote rev B, STM32WBA54CGU6        obot-cad electronics/estop/chip
//   RemoteModule   the same circuit with the STM32WBA5MMG module (rev A, not built): the green light's pin
//   RemoteEvb      ST's B-WBA5M-WPAN, a card with the module, one button and one light: the program
//                  on the bench, with a console in place of everything the card does not have
//
// The build chooses: POWER_REMOTE_BOARD (../wba/wba.cmake). A board is its
// nets by pin, one table of what every pin is (worked out when the firmware
// is compiled, as the other obot3 boards have theirs), and the ports on
// them. The application (remote_app.cpp) is the same for all and knows a
// board by these functions:
//
//   start()                    pins, display, dock: once
//   read(in)                   buttons, dock, cell into the logic's inputs
//   light(lights)              the three status lights
//   show(screen, now)          the display
//   service(state)             after the logic, every tick: the dock (or the console). May replace the pairing.
//   beacon()                   true: the heartbeat goes out though no robot is heard (a test)
//   may_stop(in, out)          Stop mode between events is allowed now
//   tick_ms(in, out)           how often to run
//
// Functions of the base take "this auto& self": the pins they use are those
// of the class the build chose, so RemoteModule only has to name its pin, and
// the table follows.
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include "port.h"
#include "../wba/display.h"
#include "../../bootloader/bootloader_relay.h"
#include "../../bootloader/bootloader_serial.h"
import power.messages;
import power.logic;
import power.dock;
import power.screen;
import power.console;
import power.wba_gpio;
import power.wba_uart;

// What the application shows its board every tick, after the logic has run
struct RemoteState {
    uint32_t now_ms;
    const uint8_t* address;         // this remote's radio address
    Pairing* pairing;               // what is stored. A board that changes it calls pairing_changed() at once,
    void (*pairing_changed)();      // which writes it to the flash (radio stopped) and starts using it
    const RemoteInputs* in;
    const RemoteOutputs* out;
    bool linked;                    // the robot is heard
    RobotStatus robot;              // what it said last
    int8_t rssi;                    // of its last frame, dBm
    uint32_t heard;                 // frames of the robot taken, since start
    uint32_t sent;                  // heartbeats made, this session
};

// Every pin of the remote that is `Board`
template <typename Board>
consteval GPIOInit remote_pins() {
    GPIOInit init{};
    // the buttons, pulled up on the board; the dock's 5 V through a divider. Each wakes the remote.
    gpio_use(init, Board::stop_closed, {.net = "ESTOP_A", .mode = GPIOMode::INPUT, .wake = GPIOWake::BOTH});
    gpio_use(init, Board::stop_open, {.net = "ESTOP_B", .mode = GPIOMode::INPUT, .wake = GPIOWake::BOTH});
    gpio_use(init, Board::pause, {.net = "PAUSE", .mode = GPIOMode::INPUT, .wake = GPIOWake::BOTH});
    gpio_use(init, Board::dock_detect, {.net = "DOCK_DET", .mode = GPIOMode::INPUT, .wake = GPIOWake::BOTH});
    gpio_use(init, Board::charging, {.net = "CHG_STAT", .mode = GPIOMode::INPUT});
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
    gpio_use(init, Board::cell, {.net = "VCELL_SNS", .function = "adc4 in8"});
    return init;
}

// ---- e-stop remote rev B: STM32WBA54CGU6 -------------------------------------------------------
// From obot-cad electronics/estop/design.py (PORTS) with OBOT_RADIO=chip.
struct RemoteWba54 {
    static constexpr const char* name = "e-stop remote rev B (STM32WBA54)";
    static constexpr Pin stop_closed{'B', 2};       // red button, normally closed contact: low = closed = button out
    static constexpr Pin stop_open{'B', 1};         // its normally open contact: low = closed = button in
    static constexpr Pin pause{'C', 13};            // low = down
    static constexpr Pin dock_detect{'B', 6};       // high on the dock: a divider from the dock's 5 V
    static constexpr Pin charging{'B', 0};          // low while the charger charges
    static constexpr Pin red{'A', 3}, green{'A', 6}, blue{'B', 14};     // lit when low
    static constexpr Pin lcd_select{'A', 5}, lcd_on{'B', 9};
    // where the processor has the function, and the board therefore the net
    static constexpr Pin lcd_clock{'A', 0}, lcd_data{'B', 8};           // SPI3
    static constexpr Pin dock_data{'B', 12};                            // USART1's TX pin
    static constexpr Pin cell{'A', 1};                                  // ADC4 channel 8, behind 1 M / 1 M

    // (115200 baud, with its interrupt: the dock also carries this remote's program to its bootloader)
    static constexpr UARTInit dock_port{.port = UARTPort::USART_1, .baud = 115'200, .one_wire = true, .receive_interrupt = true};

    Display display;
    OneWire<dock_port, 256> dock_wire;
    LinkReceiver from_dock;
    DockRemote dock;
    uint32_t hello_ms = 0;
    uint16_t cell_mv = 0;
    uint32_t measured_ms = 0;

    void start(this auto& self) {
        device_pin_config<remote_pins<std::remove_cvref_t<decltype(self)>>()>();
        device_uart_config<dock_port>();
        self.display.start(self.lcd_select, self.lcd_on);
    }

    void read(this auto& self, RemoteInputs& in) {
        if (in.now_ms - self.measured_ms >= 1000 || self.measured_ms == 0) {
            self.cell_mv = static_cast<uint16_t>(port_adc_mv() * 2);
            self.measured_ms = in.now_ms;
        }
        in.contact_a_closed = !self.stop_closed.read();
        in.contact_b_closed = !self.stop_open.read();
        in.pause_button = !self.pause.read();
        in.docked = self.dock_detect.read();
        in.charging = !self.charging.read();
        in.cell_mv = self.cell_mv;
    }

    void light(this auto& self, const Lights& lights) {
        self.red.write(!lights.red);
        self.green.write(!lights.green);
        self.blue.write(!lights.blue);
    }

    void show(const ScreenData& screen, uint32_t now_ms) { display.update(screen, now_ms); }

    // The dock (power.dock): HELLO twice a second while on it, and the key the robot answers with
    void service(const RemoteState& state) {
        uint8_t byte, frame[link_frame_max];
        if (!state.in->docked) return;
        dock_wire.poll();
        while (dock_wire.read(byte)) {
            if (!from_dock.put(byte)) continue;
            if (from_dock.kind() == BOOTLOADER_SERIAL_REQUEST) {        // for the bootloader: there is nobody behind a remote
                uint8_t request[sizeof(BootloaderRequest)];
                for (std::size_t k = 0; k < from_dock.length(); k++) request[k] = from_dock.payload()[k];
                BootloaderReply reply;
                bool enter;
                if (bootloader_application(request, from_dock.length(), true, reply, enter) != BootloaderFor::HERE) continue;
                dock_wire.write(frame, bootloader_serial_frame(BOOTLOADER_SERIAL_REPLY, reinterpret_cast<const uint8_t*>(&reply),
                                                               bootloader_reply_size(reply.length), frame));
                if (enter) {
                    for (uint32_t tries = 0; !dock_wire.idle() && tries < 2'000'000; tries = tries + 1) {}      // the reply goes out first
                    port_enter_bootloader();
                }
                continue;
            }
            bool changed;
            const std::size_t length = dock.receive(from_dock.kind(), from_dock.payload(), from_dock.length(), state.address, *state.pairing, changed, frame);
            if (changed) state.pairing_changed();
            if (length != 0) dock_wire.write(frame, length);
        }
        if (state.now_ms - hello_ms >= 500) {
            dock_wire.write(frame, dock.hello(*state.pairing, state.address, state.out->status.cell_level < 5, frame));
            hello_ms = state.now_ms;
        }
    }

    bool beacon() const { return false; }

    // Asleep between the radio's events whenever the dock's UART is not in use;
    // with the radio off too, awake only twice a second for the display, and
    // when a button or the dock wakes it.
    bool may_stop(const RemoteInputs& in, const RemoteOutputs&) const { return !in.docked; }
    uint32_t tick_ms(const RemoteInputs& in, const RemoteOutputs& out) const { return out.radio_on || in.docked || in.pause_button ? 20 : 500; }
};

// ---- the same circuit with the STM32WBA5MMG module (rev A, not built) ----------------------------
struct RemoteModule : RemoteWba54 {
    static constexpr const char* name = "e-stop remote rev A (STM32WBA5MMG)";
    static constexpr Pin green{'A', 4};             // the chip's package does not have PA4: there it is PA6
};

// ---- ST's B-WBA5M-WPAN (MB2131): the STM32WBA5MMG module on a card ---------------------------------
// From ST's UM3450 rev 1 and its board support package. What the card has of a remote:
//
//   PC13  button B2: the PAUSE button's pin, but HIGH when down, and pulled down in the processor
//   PA1   light LD1, blue, lit when low (the cell's ADC pin on the remote: no cell here)
//   PB12 / PA8  USART1 at the debug probe's connector (CN3, STDC14 pins 14 and 13), which an
//         STLINK-V3 shows the PC as a serial port: the console, 115200 baud, in place of the dock
//
// It has no red button, no dock, no cell, no display and one light: the
// console stands in (power.console has its commands). LD1 is lit whenever any
// of the three lights would be. The key and the robot's address, which the
// dock would bring, are typed in ("pair"); they are stored as on the remote.
struct RemoteEvb : RemoteWba54 {
    static constexpr const char* name = "B-WBA5M-WPAN (STM32WBA5MMG) as the e-stop remote";
    static constexpr Pin led{'A', 1};
    static constexpr Pin console_out{'B', 12}, console_in{'A', 8};      // USART1

    // Every pin of the card that is used. The console's port is ST's log, and ST's code has made
    // its two pins what they are before this table is written: said again here, or the table
    // would undo it. The debugger keeps its pins: this is a board for the bench.
    static consteval GPIOInit pins() {
        GPIOInit init{};
        gpio_use(init, led, {.net = "LD1", .mode = GPIOMode::OUTPUT, .bsrr = GPIOSet::SET});
        gpio_use(init, pause, {.net = "B2", .mode = GPIOMode::INPUT, .pullupd = GPIOPullUpD::PULL_DOWN, .wake = GPIOWake::BOTH});
        gpio_use(init, console_out, {.net = "T_VCP_RX", .function = "usart1 tx", .mode = GPIOMode::ALTERNATE, .af = GPIOAF::AF7});
        gpio_use(init, console_in, {.net = "T_VCP_TX", .function = "usart1 rx", .mode = GPIOMode::ALTERNATE, .af = GPIOAF::AF7});
        gpio_use_debugger(init);
        return init;
    }

    // typed in, in place of what is not there
    bool button_in = false, wire_off = false, docked = false;
    uint16_t typed_cell_mv = 3900;
    uint32_t pause_since = 0, pause_for = 0;        // PAUSE held down from the console
    bool beacon_on = false, sleep_on = false;

    ConsoleLine line;
    uint32_t boot_ms = 0;           // the "boot" command, when
    bool reported = false;
    RemoteStatus said{};
    RobotStatus robot{};
    bool linked = false, radio_on = false;

    void start() {
        device_pin_config<pins()>();
        port_console_init();
        Text<160> text;
        text << "\r\n"
             << name << "\r\n? for the commands\r\n";
        write(text);
    }

    void read(RemoteInputs& in) {
        in.contact_a_closed = !button_in && !wire_off;      // a wire off: neither contact closed
        in.contact_b_closed = button_in && !wire_off;
        in.pause_button = pause.read() || in.now_ms - pause_since < pause_for;
        in.docked = docked;
        in.charging = false;
        in.cell_mv = typed_cell_mv;
    }

    void light(const Lights& lights) { led.write(!(lights.red || lights.green || lights.blue)); }
    void show(const ScreenData&, uint32_t) {}

    void service(const RemoteState& state) {
        char c;
        // (a moment after the command, so that what was said about it is out)
        if (boot_ms != 0 && state.now_ms - boot_ms > 200) port_enter_bootloader();
        while (port_console_read(&c)) {
            const std::string_view echo = line.put(c);
            port_console_write(echo.data(), echo.size());
            if (line.ready) run(parse_console(line.text()), state);
        }
        report(state);
    }

    bool beacon() const { return beacon_on; }
    // The console hears nothing in Stop mode: only when asked to, and not while the radio is up
    // (it stays up for 30 s after B2, which is the way back to a console that listens)
    bool may_stop(const RemoteInputs&, const RemoteOutputs& out) const { return sleep_on && !out.radio_on; }
    uint32_t tick_ms(const RemoteInputs& in, const RemoteOutputs& out) const { return may_stop(in, out) ? 500 : 20; }

 private:
    template <std::size_t N>
    static void write(const Text<N>& text) {
        port_console_write(text.data, text.length);
    }

    void run(const ConsoleCommand& command, const RemoteState& state) {
        Text<200> text;
        switch (command.kind) {
            case ConsoleKind::HELP:
                port_console_write(console_help.data(), console_help.size());
                return;
            case ConsoleKind::INFO:
                info(state);
                return;
            case ConsoleKind::STOP:
                button_in = !button_in;
                return;         // report() says what came of it
            case ConsoleKind::WIRING:
                wire_off = !wire_off;
                text << (wire_off ? "a wire is off the red button\r\n" : "the red button's wires are on\r\n");
                break;
            case ConsoleKind::PAUSE:
            case ConsoleKind::HOLD:
                pause_since = state.now_ms;
                pause_for = command.kind == ConsoleKind::PAUSE ? 200 : long_press_ms + 500;
                text << (command.kind == ConsoleKind::PAUSE ? "PAUSE pressed\r\n" : "PAUSE held\r\n");
                break;
            case ConsoleKind::DOCK:
                docked = !docked;
                text << (docked ? "on the dock\r\n" : "off the dock\r\n");
                break;
            case ConsoleKind::CELL:
                typed_cell_mv = static_cast<uint16_t>(command.number);
                text << "cell " << command.number << " mV\r\n";
                break;
            case ConsoleKind::PAIR:
                *state.pairing = command.pairing;
                state.pairing_changed();
                text << "paired with ";
                text.address(state.pairing->peer) << "\r\n";
                break;
            case ConsoleKind::UNPAIR:
                *state.pairing = Pairing{};
                state.pairing_changed();
                text << "not paired\r\n";
                break;
            case ConsoleKind::BEACON:
                beacon_on = !beacon_on;
                text << (beacon_on ? "beacon on: the heartbeat goes out every 20 ms, session 0\r\n" : "beacon off\r\n");
                break;
            case ConsoleKind::SLEEP:
                sleep_on = !sleep_on;
                text << (sleep_on ? "sleep on: Stop mode once the radio is off (B2 wakes, and the console with it for 30 s)\r\n" : "sleep off\r\n");
                break;
            case ConsoleKind::BOOT:
                text << "into the bootloader: LD1 blinks, and this port takes a program (scripts/load_can.py --serial)\r\n";
                boot_ms = state.now_ms | 1;
                break;
            case ConsoleKind::UNKNOWN:
                text << "? for the commands\r\n";
                break;
        }
        write(text);
    }

    void info(const RemoteState& state) {
        Text<200> text;
        text << name << "\r\n  address ";
        text.address(state.address) << (state.pairing->valid ? ", paired with " : ", not paired");
        if (state.pairing->valid) text.address(state.pairing->peer);
        text << "\r\n";
        write(text);
        text = {};
        text << "  ";
        describe(text, state.out->status);
        text << "\r\n";
        write(text);
        text = {};
        text << "  radio " << (state.out->radio_on ? "on" : "off") << ", heartbeats made " << state.sent << ", frames of the robot " << state.heard;
        if (state.linked) text << ", the last at " << static_cast<int32_t>(state.rssi) << " dBm";
        text << "\r\n  robot: ";
        if (state.linked) {
            describe(text, state.robot);
        } else {
            text << "not heard";
        }
        text << "\r\n  beacon " << (beacon_on ? "on" : "off") << ", sleep " << (sleep_on ? "on" : "off") << "\r\n";
        write(text);
    }

    // a line whenever something a person would look at the remote for has changed
    void report(const RemoteState& state) {
        const RemoteStatus& now = state.out->status;
        Text<200> text;
        if (!reported || now.stop != said.stop || now.pause_presses != said.pause_presses || now.power_request != said.power_request ||
            now.cell_level != said.cell_level) {
            describe(text, now);
            text << "\r\n";
        }
        if (!reported || state.out->radio_on != radio_on) {
            text << (!state.out->radio_on ? "idle: radio off\r\n" : state.pairing->valid ? "awake: listening for the robot\r\n"
                                                                                         : "awake: not paired, nothing on the air\r\n");
        }
        if (state.linked != linked && reported) text << (state.linked ? "" : "robot: lost\r\n");
        if (state.linked && (!linked || state.robot.state != robot.state || state.robot.faults != robot.faults || state.robot.bus_on != robot.bus_on ||
                             state.robot.remote_linked != robot.remote_linked)) {
            text << "robot: ";
            describe(text, state.robot);
            text << "\r\n";
        }
        said = now;
        radio_on = state.out->radio_on;
        linked = state.linked;
        robot = state.robot;
        reported = true;
        if (text.length != 0) write(text);
    }
};
