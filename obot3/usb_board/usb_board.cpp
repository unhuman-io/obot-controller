#include "control/chrono_types.h"
#include <atomic>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include "../motorlib/task.h"   // device header first: the device.* modules carry it in their global module fragment
#include "../motorlib/motor_messages/motor_messages.h"
#include "text_api.h"
#include "usb/usb_text.h"
#include "calibration/calibration_text.h"
import device.rcc_init;
import device.gpio_init;
import device.irq_init;
import device.flash;
import device.system;
import device.usb;
import usb.device;
import calibration;

// usb_board: an obot_g474 motor board on USB with its motor off. It is the
// USB device (usb/usb_device.cppm), the text api over it and the calibration
// in the flash (calibration/calibration.cppm), for the boards' firmware to be
// built on and for a test on any of them: the gate driver stays disabled and
// no pin of the power stage is driven.
//
// It is linked to the start of the flash and is loaded with dfu-util, through
// the processor's own bootloader, as the obot_g474 firmware is. A board in a
// rack has no other way in, so what can go wrong ends in that bootloader:
//   - the watchdog, when the background stops or after a fault
//   - no host has configured the device 10 s after the start
// The second is for a board that is tested. One that has to come up before
// its computer does can not have it.

constexpr char board_name[] = "usb_board";
constexpr uint32_t configure_timeout_s = 10;

// ---------------------------------------------------------------- hardware

constexpr auto board_rcc_clock_init = RCCClockInit{};       // 170 MHz from the 24 MHz crystal
constexpr auto board_rcc_init = RCCInit{
    .gpiod = RCCEnable::ENABLED,
    .gpioc = RCCEnable::ENABLED,
    .gpiob = RCCEnable::ENABLED,
    .gpioa = RCCEnable::ENABLED,
    .usb = RCCEnable::ENABLED,
    .crs = RCCEnable::ENABLED,
    .syscfg = RCCEnable::ENABLED};

// The USB's pins, PA11 and PA12, are its own once it is on, and stay analog here
constexpr auto board_gpio_init = []() consteval {
    constexpr auto output = []<std::size_t N>(auto& pin, GPIOSet level, const char (&function)[N]) consteval {
        pin.mode = GPIOMode::OUTPUT;
        pin.bsrr = level;
        pin.function = function;
    };
    GPIOInit init = get_default_gpio_init();
    output(init.c[13], GPIOSet::RESET, "drv enable");       // low: the motor is off
    output(init.a[4], GPIOSet::SET, "spi1 cs drv8323s");
    output(init.c[4], GPIOSet::SET, "spi1 cs bmi270");
    output(init.d[2], GPIOSet::SET, "spi3 cs motor encoder");
    output(init.b[8], GPIOSet::RESET, "led b");
    return init;
}();

void usb_isr();
constexpr auto board_irq_init = []() consteval {
    IRQInit init{};
    init.irq[USB_LP_IRQn] = {.handler = usb_isr, .priority = 1};
    return init;
}();

extern "C" void Reset_Handler();
__attribute__((section(".isr_vector"), used)) constinit const auto vector_table = []() consteval {
    auto table = get_vector_table<board_irq_init>(&_estack, Reset_Handler);
    table.vector[NonMaskableInt_IRQn + 15] = flash_ecc_interrupt;
    return table;
}();

// The first thing out of reset, before there are any variables
void clock_config() {
    system_start();
    watchdog_start();
    device_rcc_clock_config<board_rcc_clock_init>();
}

// ------------------------------------------------------------- calibration

// This project's: two values to test with, that could be a sensor's
struct BoardCalibration {
    static constexpr uint16_t id = 1;
    int32_t zero = 0;
    float gain = 1;
};

struct BoardFlash {
    static const uint8_t* at(uint32_t address) { return reinterpret_cast<const uint8_t*>(address); }
    static uint32_t erase(uint32_t address) {
        watchdog_kick();
        flash_unlock();
        const uint32_t errors = flash_erase_page(address);
        flash_lock();
        return errors;
    }
    static uint32_t program(uint32_t address, uint32_t low, uint32_t high) {
        flash_unlock();
        const uint32_t errors = flash_program(address, low, high);
        flash_lock();
        return errors;
    }
};
// At the end of the flash, 4K apart: a page is 2K or 4K
using Calibration = CalibrationStore<BoardCalibration, BoardFlash, 0x08080000 - CALIBRATION_SIZE, 0x08080000 - CALIBRATION_SIZE + 0x1000>;
BoardCalibration calibration_data;
bool calibration_allowed() { return true; }     // the motor is off here

// --------------------------------------------------------------------- usb

char serial_number[13];
extern const USBApplication usb_application;
constinit USBDevice<USBPort, usb_application> usb;

volatile uint32_t host_timestamp, commands;
volatile bool reset_request, bootloader_request;

constexpr USBApplication usb_application = {
    .string = [](USBString which) -> const char* {
        switch (which) {
            case USB_STRING_MANUFACTURER: return "Unhuman Inc.";
            case USB_STRING_PRODUCT: return "OBOT motor controller";
            case USB_STRING_SERIAL: return serial_number;
            case USB_STRING_VERSION: return OBOT3_VERSION " " __DATE__ " " __TIME__;
            case USB_STRING_NAME: return board_name;
            case USB_STRING_DFU: return "ST DFU mode";
            default: return "";
        }
    },
    .text = [](const uint8_t* data, uint32_t length) { usb_text_received(data, length); },
    .command = [](const uint8_t* data, uint32_t length) {
        if (length < sizeof(obot::MotorCommand)) return;
        obot::MotorCommand command;
        std::memcpy(&command, data, sizeof(command));
        host_timestamp = command.host_timestamp;
        commands = commands + 1;
        if (command.mode_desired == obot::BOARD_RESET) reset_request = true; },
    .detach = [] { bootloader_request = true; },
};

void usb_isr() { USBPort::interrupt(usb); }

// ---------------------------------------------------------------- text api
//   name, config, serial, version, messages_version
//   <variable>, <variable>=<value>, api_length, api_name=<n>, help
//   cal_save, cal_load, cal_erase       see calibration/calibration_text.h
//   go_to_bootloader=b007, reset        into the processor's bootloader at the reset

volatile uint32_t background_cycles_max;

constexpr TextVariable text_variables[] = {
    text_int("cal_zero", [] { return static_cast<int64_t>(calibration_data.zero); }, [](int64_t v) { calibration_data.zero = v; }),
    text_float("cal_gain", [] { return calibration_data.gain; }, [](float v) { calibration_data.gain = v; }),
    text_int("cal_sequence", [] { return static_cast<int64_t>(Calibration::sequence()); }),
    text_int("usb_errors", [] { return static_cast<int64_t>(USBPort::errors); }),
    text_int("usb_resets", [] { return static_cast<int64_t>(USBPort::resets); }),
    text_int("commands", [] { return static_cast<int64_t>(commands); }),
    text_int("background_cycles_max", [] { return static_cast<int64_t>(background_cycles_max); }, [](int64_t) { background_cycles_max = 0; }),
    text_int("cpu_frequency", [] { return static_cast<int64_t>(CPU_FREQUENCY_HZ); }),
};

bool bootloader_at_reset;

void text_request(const char* request, TextOut& out) {
    const auto is = [request](const char* name) { return std::strcmp(request, name) == 0; };
    if (is("name") || is("config")) {
        out.put(board_name);
    } else if (is("serial")) {
        out.put(serial_number);
    } else if (is("messages_version")) {
        out.put(MOTOR_MESSAGES_VERSION);
    } else if (is("version")) {
        out.put(OBOT3_VERSION);
    } else if (is("go_to_bootloader=b007")) {
        bootloader_at_reset = true;
        out.put("b007");
    } else if (is("reset")) {
        (bootloader_at_reset ? bootloader_request : reset_request) = true;
    } else if (is("api_length")) {
        out.put_number(static_cast<int64_t>(std::size(text_variables)));
    } else if (std::strncmp(request, "api_name=", 9) == 0) {
        uint32_t index = 0;
        const char* const end = request + std::strlen(request);
        const auto number = std::from_chars(request + 9, end, index);
        if (number.ec == std::errc{} && number.ptr == end && index < std::size(text_variables)) out.put(text_variables[index].name);
    } else if (is("help")) {
        out.put_number(static_cast<int64_t>(std::size(text_variables)));
        out.put(" variables:\n");
        for (const TextVariable& variable : text_variables) {
            out.put(variable.name);
            out.put('\n');
        }
    } else if (!calibration_request<Calibration>(request, calibration_data, calibration_allowed(), out)) {
        text_variable_request(text_variables, request, out);
    }
}

// ------------------------------------------------------------------- tasks

CycleScheduler sched;
volatile uint32_t* const cpu_clock = &DWT->CYCCNT;

// 10 kHz: the status, of a motor that is off
GlobalTask<void, 2, 160> status_task(CycleScheduler& sched) {
    uint32_t wake_time = get_clock();
    while (true) {
        wake_time += CPU_FREQUENCY_HZ / 10'000;
        // late: a whole period from now on. Two in a row would be closer than tx_newest may have them
        if (static_cast<int32_t>(get_clock() - wake_time) > 0) wake_time = get_clock() + CPU_FREQUENCY_HZ / 10'000;
        co_await sched.delay_until(wake_time);      // first: the task starts before pin_config
        obot::MotorStatusRegular status{};
        status.mcu_timestamp = get_clock();
        status.host_timestamp_received = host_timestamp;
        status.flags.mode = obot::OPEN;
        usb.send_status(&status, sizeof(status));
    }
}

// The led, the resets, and the way out for a board that no host finds
GlobalTask<void, 3, 96> system_task(CycleScheduler& sched) {
    uint32_t ticks = 0;
    bool was_configured = false;
    while (true) {
        co_await sched.async_delay_us(100'000);
        ticks++;
        if (ticks % 5 == 0) gpio_set(gpio_port<'B'>(), 8);
        else gpio_clear(gpio_port<'B'>(), 8);
        was_configured |= usb.configured();
        if (!was_configured && ticks > 10 * configure_timeout_s) bootloader_request = true;
        if (bootloader_request || reset_request) {
            USBPort::disconnect();
            co_await sched.async_delay_us(10'000);
            if (bootloader_request) system_reset_to_bootloader();
            system_reset();
        }
    }
}

auto text_task_instance = usb_text_task<USBPort>(sched, usb, text_request, calibration_request_time_us);
auto status_task_instance = status_task(sched);
auto system_task_instance = system_task(sched);

void pin_config() {
    device_rcc_config<board_rcc_init>();
    device_pin_config<board_gpio_init>();
    system_serial_number(serial_number);
    Calibration::load(calibration_data);
    USBPort::start();
    usb.reset();
    device_irq_config<board_irq_init>(vector_table);
    USBPort::connect();
}

void tim2_isr() {}
void os_loop() {
    const uint32_t start = get_clock();
    sched.poll();
    watchdog_kick();
    const uint32_t cycles = get_clock() - start;
    if (cycles > background_cycles_max) background_cycles_max = cycles;
}
