#include <atomic>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include "control/chrono_types.h"
#include "motor_board.h"
#include "basic_config.h"
#include "system.h"
#include "text_api.h"
#include "usb/usb_text.h"
#include "calibration/calibration_text.h"
#include "ubsan/ubsan.h"

// The firmware of an obot_g474 motor board with a motor, on USB: the wheels of
// the robot among others. motor_board.h is the hardware, board_config.h of the
// configuration the motor and its encoder, control/supervisor.cppm the start
// and the faults, calibration/ what belongs to the one board.
//
// It is behind the USB bootloader (bootloader/usb_bootloader.cpp), where a loop
// or a background that stops ends, by the watchdog, and is loaded with dfu-util.

// ---------------------------------------------------------------- the loops

struct HostCommand {
    static inline constinit Latest<obot::MotorCommand> latest{};
};
// What the controllers get: the supervisor's choice
struct SupervisedCommand {
    static inline obot::MotorCommand command{};
    static inline uint32_t count = 0;
    static obot::MotorCommand read(uint32_t& count_out) {
        count_out = count;
        return command;
    }
};

constexpr auto controller_param = [] {
    MotorControllerParam param = board_config.controller;
    param.rollover = BoardFastLoopSensors::rad_per_count * BoardFastLoopSensors::rollover;
    return param;
}();

constinit Supervisor<board_config.supervisor, 1.f / main_loop_frequency_hz> supervisor{};
SupervisorInput supervisor_input();     // below: they look at both loops
void main_loop_sense();
void main_loop_done(const obot::MotorStatusRegular& status);

// The motor's temperature. While the motor is controlled a probe's d current comes on top now and then
constexpr bool has_winding = board_config.winding.resistance_25 != 0;
constinit WindingTemperature<board_config.winding, 1.f / main_loop_frequency_hz> winding{};
template <typename FastLoopStatus>
float winding_update(const FastLoopStatus& s, const obot::MotorCommand& command) {
    if constexpr (!has_winding) return 0;
    return winding.update({.i_d = s.controller.i_d,
                           .i_q = s.controller.i_q,
                           .v_d = s.controller.v_d,
                           .electrical_position = s.measured.motor_electrical_position,
                           .velocity = s.measured.motor_velocity,
                           .velocity_desired = command.velocity_desired,
                           .bus_voltage = s.measured.vbus,
                           .controlled = (command.mode_desired == obot::VELOCITY || command.mode_desired == obot::POSITION) && supervisor.phase == SupervisorPhase::RUN && !supervisor.fault &&
                                         !(recorder.active() && excitation.config.axis != Excitation::NONE),    // not on top of a test signal
                           // not into a recording. One that only waits for its trigger is none: at a start the
                           // recorder waits for an alignment, which a board with a stored zero never makes
                           .automatic = !recorder.running()});
}

// How far off the electrical zero is, while the motor turns
constexpr bool has_zero_check = has_winding && board_config.inductance != 0;
constexpr uint32_t zero_check_divider = 10;
constinit ZeroCheck<ZeroCheckParam{.inductance = board_config.inductance, .num_poles = board_config.foc.num_poles, .deadband = board_config.winding.deadband},
                    static_cast<float>(zero_check_divider) / main_loop_frequency_hz>
    zero_check{};
template <typename FastLoopStatus>
void zero_check_update(const FastLoopStatus& s) {
    if constexpr (!has_zero_check) return;
    static uint32_t tick = zero_check_divider / 2;          // not in the pass in which the winding has its slow part
    if (++tick < zero_check_divider) return;
    tick = 0;
    zero_check.update({.i_d = s.controller.i_d,
                       .i_q = s.controller.i_q,
                       .v_d = s.controller.v_d,
                       .v_q = s.controller.v_q,
                       .electrical_position = s.measured.motor_electrical_position,
                       .velocity = board_config.encoder_dir * board_config.phase_mode * s.measured.motor_velocity,
                       .bus_voltage = s.measured.vbus,
                       .resistance = winding.resistance_at(winding.temperature),
                       .running = s.controller.mode == FOCMode::CURRENT && supervisor.phase == SupervisorPhase::RUN});
}

struct BoardSensorStatus {
    float output_position;              // rad
    float torque;                       // Nm
};
struct BoardSensorPolicy {
    template <typename FastLoopStatus>
    BoardSensorStatus update(const FastLoopStatus& fast_loop) {
        main_loop_sense();
        count = count + 1;
        return {fast_loop.measured.motor_position, 0};
    }
    volatile uint32_t count = 0;
};

volatile bool calibration_busy = false;     // the flash is: the motor stays off, and the supervisor where it is

struct BoardControllerPolicy : MotorControllerPolicy<controller_param, 1.f / main_loop_frequency_hz, SupervisedCommand> {
    using Controllers = MotorControllerPolicy<controller_param, 1.f / main_loop_frequency_hz, SupervisedCommand>;
    template <typename Status>
    typename Status::ExpectedCommand update(const Status& s) {
        if (calibration_busy) {
            // The supervisor stands still: an alignment would come to its end without a
            // current, and a command that clears the faults would be lost
            SupervisedCommand::command.mode_desired = obot::OPEN;
        } else {
            uint32_t count;
            const obot::MotorCommand host = HostCommand::latest.read(count);
            SupervisedCommand::command = supervisor.update(host, count, supervisor_input());
            SupervisedCommand::count = count;
        }
        // The controllers know what is left of the current, so that the velocity's integral doesn't go on beyond it
        const float current_limit = board_config.winding.current_limit != 0 ? winding.current_limit(board_temperature) : control_infinity;
        Controllers::velocity_controller.pid().output_limit_ = current_limit;
        Controllers::position_controller.pid().output_limit_ = current_limit;
        auto foc = Controllers::update(s);
        if (const float probe = winding_update(s.fast_loop, SupervisedCommand::command); probe != 0 && foc.foc.mode == FOCMode::CURRENT) foc.foc.i_d += probe;
        zero_check_update(s.fast_loop);
        // whatever it comes from: a controller, the host's torque or its current
        if constexpr (board_config.winding.current_limit != 0) foc.foc.i_q = fsat(foc.foc.i_q, current_limit);

        obot::MotorStatusRegular out = status.read();
        out.iq_desired = foc.foc.i_q;
        out.flags.error = supervisor.error();
        if (supervisor.fault) out.flags.mode = obot::FAULT;
        out.joint_velocity = out.motor_velocity;
        main_loop_done(out);
        return foc;
    }
};

struct BoardConfig : BasicDefaultConfig {
    constexpr BoardConfig() {
        fast_loop_frequency = pwm_frequency_hz;
        main_loop_frequency = main_loop_frequency_hz;
    }
    using FastLoopSensorPolicy = BoardFastLoopSensors;
    using FastLoopControllerType = BoardCurrentController;
    using FastLoopOutputPolicy = BoardPWM;
    using MainLoopSensorPolicy = BoardSensorPolicy;
    using MainLoopControllerPolicy = BoardControllerPolicy;
};
template <auto config = BoardConfig{}>
struct Config : BasicConfig<config> {};
using MySystem = System<Config<>>;

// Time since pin_config, from the cpu's cycle counter, as a std::chrono clock: control/clock.cppm
inline uint32_t clock_cycles() { return DWT->CYCCNT; }
using SteadyClock = CycleClock<static_cast<uint32_t>(CPU_FREQUENCY_HZ), clock_cycles>;
static_assert(std::chrono::is_clock_v<SteadyClock>);
constinit auto& fast_loop = MySystem::fast_loop;
constinit auto& main_loop = MySystem::main_loop;

volatile uint32_t t_exec_fastloop, t_period_fastloop, t_exec_mainloop, t_exec_fastloop_max, t_exec_mainloop_max;

void fast_loop_isr() {
    static uint32_t t_last;
    const uint32_t t_start = DWT->CYCCNT;
    std::atomic_signal_fence(std::memory_order_acq_rel);
    fast_loop.output.period_begin();
    MySystem::fast_loop.update();
    recorder.step();
    adc_injected_end_of_sequence_clear<5>();
    t_period_fastloop = t_start - t_last;
    t_last = t_start;
    const uint32_t t_exec = DWT->CYCCNT - t_start;
    t_exec_fastloop = t_exec;
    if (t_exec > t_exec_fastloop_max) t_exec_fastloop_max = t_exec;
}
// From the ram: 4600 cycles instead of 6900 on the board with an iC-PZ, where the fast
// loop leaves it 40 % of the cpu. It doesn't fit into the flash's cache. The fast loop
// gains next to nothing there. gcc's assembler warns that a section of data has code in it
[[gnu::section(".data.main_loop"), gnu::noinline]]
void main_loop_isr() {
    const uint32_t t_start = DWT->CYCCNT;
    std::atomic_signal_fence(std::memory_order_acq_rel);
    SteadyClock::update();
    MySystem::main_loop.update();
    hrtim_master_cmp1_interrupt_clear();
    const uint32_t t_exec = DWT->CYCCNT - t_start;
    t_exec_mainloop = t_exec;
    if (t_exec > t_exec_mainloop_max) t_exec_mainloop_max = t_exec;
}
void tim2_isr() {}      // main.cpp polls it; the main loop has its own interrupt

// ------------------------------------------------------------- calibration

// What is measured on a board and its motor, and kept in the end of its flash.
// All the rest is in board_config.h.
struct MotorCalibration {
    static constexpr uint16_t id = 2;
    enum Valid : uint32_t {
        ELECTRICAL_ZERO = 1 << 0,
        POSITION_ZERO   = 1 << 1,
        CURRENT_BIAS    = 1 << 2,
        RESISTANCE      = 1 << 3,
    };
    uint32_t valid = 0;                     // the ones that have been set
    // where an alignment holds the rotor, in turns of the motor's shaft as an
    // unsigned 0.32 fixed point number: the same for every encoder, and differences wrap by themselves
    uint32_t electrical_zero = 0;
    int32_t position_zero = 0;              // encoder counts where the position is 0
    float current_bias[3] = {};             // A, phases a, b, c: what the sensors read without a current
    float resistance = 0;                   // ohm of a phase at 25 deg C
    uint32_t reserved = 0;
    constexpr bool has(Valid which) const { return (valid & which) != 0; }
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
// 4K apart: a page is 2K or 4K
using Calibration = CalibrationStore<MotorCalibration, BoardFlash, 0x08080000 - CALIBRATION_SIZE, 0x08080000 - CALIBRATION_SIZE + 0x1000>;
MotorCalibration calibration_data;

volatile bool zero_known = false;           // the electrical zero in use is one that was stored or found
volatile bool encoder_ok = false, bias_fault = false;
volatile float stored_bias[3];              // A, the current bias of the calibration in use, as a whole
volatile bool stored_bias_known = false;
volatile float align_difference = 0;        // electrical degrees from the stored zero to the one found last
volatile uint32_t alignments = 0;

// The stored values into the loops. With the motor off.
void calibration_apply() {
    using C = MotorCalibration;
    const C& c = calibration_data;
    auto& s = fast_loop.sensors;
    s.position_zero = c.has(C::POSITION_ZERO) ? c.position_zero : 0;
    if (c.has(C::RESISTANCE) && c.resistance > 0) winding.resistance_25 = c.resistance;
    stored_bias_known = false;              // the main loop compares with it
    std::atomic_signal_fence(std::memory_order_seq_cst);
    for (int i = 0; i < 3; i++) stored_bias[i] = c.current_bias[i];
    std::atomic_signal_fence(std::memory_order_seq_cst);
    stored_bias_known = c.has(C::CURRENT_BIAS);
    if (BoardEncoder::absolute && c.has(C::ELECTRICAL_ZERO)) {
        s.electrical_zero = counts_from_turn(c.electrical_zero, BoardEncoder::cpr);
        zero_known = true;
        zero_check.reset();
    }
}

// What has been measured since the start, into the calibration: for cal_save
void calibration_take() {
    using C = MotorCalibration;
    const auto& s = fast_loop.sensors;
    if (zero_known && BoardEncoder::absolute) {
        calibration_data.electrical_zero = turn_from_counts(s.electrical_zero, BoardEncoder::cpr);
        calibration_data.valid |= C::ELECTRICAL_ZERO;
    }
    if (supervisor.current_zero_known) {
        for (int i = 0; i < 3; i++) calibration_data.current_bias[i] = s.bias[i];
        calibration_data.valid |= C::CURRENT_BIAS;
    }
}

// From the main loop, once an alignment has ended
void alignment_done() {
    if (calibration_data.has(MotorCalibration::ELECTRICAL_ZERO)) {
        const uint32_t found = turn_from_counts(fast_loop.sensors.electrical_zero, BoardEncoder::cpr);
        // times the electrical turns in one of the shaft, it wraps once per electrical turn
        const int32_t electrical = (found - calibration_data.electrical_zero) * static_cast<uint32_t>(board_config.foc.num_poles);
        align_difference = electrical * (360.f / 4294967296.f);
    }
    zero_known = true;
    zero_check.reset();
    alignments = alignments + 1;
}

// --------------------------------------------------------- around the loops

SupervisorInput supervisor_input() {
    const bool overcurrent = fast_loop.sensors.overcurrent;
    if (overcurrent) fast_loop.sensors.overcurrent = false;     // the supervisor keeps it
    if (supervisor.aligned) {
        supervisor.aligned = false;
        alignment_done();
    }
    return {
        .driver_ready = gate_driver_ready,
        .driver_fault = gate_driver_ready && gate_driver_fault(),
        .encoder_fault = fast_loop.sensors.encoder.fault(),
        .overcurrent = overcurrent && supervisor.current_zero_known,    // the zero comes from that of an amplifier that was off
        .init_failure = !encoder_ok || bias_fault || gate_driver_failed,
        .zero_known = zero_known,
        .bus_voltage = fast_loop.sensors.vbus,
    };
}

volatile float v3v3 = 3.3f;
volatile float vbus_lowest = 0;             // V, of the single readings since the gate driver's start began

// The bus voltage, and the zero of the current sensors: quickly while there
// is no voltage on the motor, and slowly for as long as it runs. With the
// motor braked the low sides are always on, and its current would be taken for
// the zero.
void main_loop_sense() {
    constexpr float divider = 13.7f / (215 + 13.7f);
    constexpr float vbus_alpha = .01f, zero_alpha = .002f, run_alpha = .0001f;     // 16 Hz, 3 Hz, 0.16 Hz
    auto& s = fast_loop.sensors;
    static bool started, bias_started;
    const float vbus = adc_read<1>() * (v3v3 / 4096 / divider);
    s.vbus = started ? s.vbus + vbus_alpha * (vbus - s.vbus) : vbus;
    if (vbus < vbus_lowest) vbus_lowest = vbus;
    started = true;
    // Without its supply or its enable the gate driver's amplifiers are at 0 V, which is 82 A
    // on a wheel: nothing to learn from, and after it the zero is measured anew
    if (!gate_driver_ready || s.vbus < board_config.supervisor.bus_voltage_min) {
        bias_started = false;
        supervisor.current_zero_known = false;
        return;
    }
    if (fast_loop.output.mode == FOCMode::BRAKE) return;
    if (!bias_started) {
        // close to it from the first reading on
        for (int i = 0; i < 3; i++) s.bias[i] = s.zero_reading(i);
        bias_started = true;
    }
    const float alpha = supervisor.current_zero_known ? run_alpha : zero_alpha;
    constexpr float change_max = 2;                 // A against the stored one
    bool bad = false;
    for (int i = 0; i < 3; i++) {
        s.bias[i] = s.bias[i] + alpha * (s.zero_reading(i) - s.bias[i]);
        bad |= fabsf2(s.bias[i]) > board_config.bias_max;
        if (stored_bias_known) bad |= fabsf2(s.bias[i] - stored_bias[i]) > change_max;
    }
    if (bad && supervisor.current_zero_known) bias_fault = true;       // not while the filter still comes from its first reading
}

// --------------------------------------------------------------------- usb

char serial_number[13];
extern const USBApplication usb_application;
// The status goes out at the end of the main loop, whose length varies: the time between
// two of them has to be looked at
using BoardUSBPort = BasicUSBPort<USBPortConfig{.check_newest_time = true}, SteadyClock>;
constinit USBDevice<BoardUSBPort, usb_application> usb;
volatile bool reset_request, bootloader_request;

constexpr USBApplication usb_application = {
    .string = [](USBString which) -> const char* {
        switch (which) {
            case USB_STRING_MANUFACTURER: return "Unhuman Inc.";
            case USB_STRING_PRODUCT: return "OBOT motor controller";
            case USB_STRING_SERIAL: return serial_number;
            case USB_STRING_VERSION: return OBOT3_VERSION " " __DATE__ " " __TIME__;
            case USB_STRING_NAME: return board_config.name;
            case USB_STRING_DFU: return "ST DFU mode";
            default: return "";
        }
    },
    .text = [](const uint8_t* data, uint32_t length) { usb_text_received(data, length); },
    .command = [](const uint8_t* data, uint32_t length) {
        if (length < sizeof(obot::MotorCommand)) return;
        obot::MotorCommand command;
        std::memcpy(&command, data, sizeof(command));
        HostCommand::latest.write(command);
        if (command.mode_desired == obot::BOARD_RESET) reset_request = true; },
    .detach = [] { bootloader_request = true; },
};
void usb_isr() { BoardUSBPort::interrupt(usb); }

volatile float temperature = 0;             // deg C, the processor

void main_loop_done(const obot::MotorStatusRegular& status) {
    static uint32_t n;
    obot::MotorStatusRegular out = status;
    out.rr_data.type = obot::FLOAT;
    n = n < 2 ? n + 1 : 0;
    if (n == 0 || (n == 2 && !has_winding)) {
        out.rr_data.index = BUS_VOLTAGE_INDEX;
        out.rr_data.data = fast_loop.sensors.vbus;
    } else if (n == 1) {
        out.rr_data.index = MICROCONTROLLER_TEMPERATURE_INDEX;
        out.rr_data.data = temperature;
    } else {
        out.rr_data.index = MOTOR_TEMPERATURE_INDEX;
        out.rr_data.data = winding.temperature;
    }
    usb.send_status(&out, sizeof(out));
}

// -------------------------------------------------------------- interrupts

// The fast loop preempts everything, then the USB, then the main loop
constexpr auto board_irq_init = []() consteval {
    IRQInit init{};
    init.irq[ADC5_IRQn] = {.handler = fast_loop_isr, .priority = 0};
    init.irq[USB_LP_IRQn] = {.handler = usb_isr, .priority = 1};
    init.irq[HRTIM1_Master_IRQn] = {.handler = main_loop_isr, .priority = 3};
    return init;
}();

extern "C" void Reset_Handler();
__attribute__((section(".isr_vector"), used)) constinit const auto vector_table = []() consteval {
    auto table = get_vector_table<board_irq_init>(&_estack, Reset_Handler);
    table.vector[NonMaskableInt_IRQn + 15] = flash_ecc_interrupt;
    return table;
}();

// ---------------------------------------------------------------- text api
//   name, config, serial, version, messages_version
//   <variable>, <variable>=<value>, api_length, api_name=<n>, help
//   cal_save, cal_load, cal_erase       see calibration/calibration_text.h. The values
//                                       are used from a cal_load or the next start on,
//                                       and those in use stay after a cal_erase until then
//   cal_take                            the electrical zero and the current bias in use
//                                       into the cal_ variables
//   align                               finds the electrical zero again, when the host has
//                                       the motor in open mode
//   drv_regs                            of the last start of the gate driver: its control registers,
//                                       the setting and what was read back, and what the current
//                                       amplifiers said without a current
//   probe                               measures the motor's resistance, when it is controlled
//   resistance_at=<deg C>               the motor is at this temperature, and was in the last probe:
//                                       its resistance from now on, and into cal_resistance
//   recorder                            where the recorder, the test signal and the signals are: lines
//                                       of a name, an address and a length in words, then the signals
//                                       with their addresses and types
//   record, record=0                    starts the recorder and the test signal, stops them.
//                                       At a start of the board it waits for the alignment
//   $<packet>                           the gdb requests of text_api.h: memory
//   ubsan, ubsan=0, ubsan_test          in a build with the undefined behavior sanitizer (ubsan/ubsan.h): what
//                                       it found, forgets that, and one find on purpose. "off" in any other build
//   go_to_bootloader=b007, reset        into the bootloader at the reset

#define TUNE(name, value)         text_float(name, [] { return static_cast<float>(value); }, [](float v) { value = v; })
#define READ(name, value)         text_float(name, [] { return static_cast<float>(value); })
#define READ_INT(name, value)     text_int(name, [] { return static_cast<int64_t>(value); })
#define FAST_STATUS(name, member) text_float(name, [] { return static_cast<float>(fast_loop.get_status().member); })
#define CALIBRATION_INT(name, member, bit) \
    text_int(name, [] { return static_cast<int64_t>(calibration_data.member); }, [](int64_t v) { calibration_data.member = v; calibration_data.valid |= MotorCalibration::bit; })
#define CALIBRATION_FLOAT(name, member, bit) \
    text_float(name, [] { return calibration_data.member; }, [](float v) { calibration_data.member = v; calibration_data.valid |= MotorCalibration::bit; })
// The main loop's filter: it is changed between two of its passes
#define NOTCH(name, member) \
    text_float(name, [] { return main_loop.controller.velocity_controller.get_notch().member; }, [](float v) { \
        NotchParam notch = main_loop.controller.velocity_controller.get_notch(); \
        notch.member = v; \
        NVIC_DisableIRQ(HRTIM1_Master_IRQn); \
        main_loop.controller.velocity_controller.set_notch(notch); \
        NVIC_EnableIRQ(HRTIM1_Master_IRQn); })
constexpr TextVariable text_variables[] = {
    // the calibration: setting one marks it as valid
    CALIBRATION_INT("cal_electrical_zero", electrical_zero, ELECTRICAL_ZERO),
    CALIBRATION_INT("cal_position_zero", position_zero, POSITION_ZERO),
    CALIBRATION_FLOAT("cal_ia_bias", current_bias[0], CURRENT_BIAS),
    CALIBRATION_FLOAT("cal_ib_bias", current_bias[1], CURRENT_BIAS),
    CALIBRATION_FLOAT("cal_ic_bias", current_bias[2], CURRENT_BIAS),
    text_int("cal_valid", [] { return static_cast<int64_t>(calibration_data.valid); }, [](int64_t v) { calibration_data.valid = v; }),
    READ_INT("cal_sequence", Calibration::sequence()),

    // the current controllers
    TUNE("ikp", fast_loop.controller.pi_q().kp),
    TUNE("iki", fast_loop.controller.pi_q().ki),
    TUNE("iki_limit", fast_loop.controller.pi_q().ki_limit),
    TUNE("imax", fast_loop.controller.pi_q().command_max),
    TUNE("idkp", fast_loop.controller.pi_d().kp),
    TUNE("idki", fast_loop.controller.pi_d().ki),
    TUNE("idki_limit", fast_loop.controller.pi_d().ki_limit),
    TUNE("idmax", fast_loop.controller.pi_d().command_max),
    // the position and velocity controllers
    TUNE("kp", main_loop.controller.position_controller.pid().kp_),
    TUNE("kd", main_loop.controller.position_controller.pid().kd_),
    TUNE("ki", main_loop.controller.position_controller.pid().ki_),
    TUNE("ki_limit", main_loop.controller.position_controller.pid().ki_limit_),
    TUNE("max", main_loop.controller.position_controller.pid().command_max_),
    TUNE("vkp", main_loop.controller.velocity_controller.pid().kp_),
    TUNE("vki", main_loop.controller.velocity_controller.pid().ki_),
    TUNE("vki_limit", main_loop.controller.velocity_controller.pid().ki_limit_),
    TUNE("vmax", main_loop.controller.velocity_controller.pid().command_max_),
    text_float("vvel_filter", [] { return main_loop.controller.velocity_controller.get_velocity_filter_frequency(); }, [](float hz) { main_loop.controller.velocity_controller.set_velocity_filter_frequency(hz); }),
    NOTCH("vnotch", frequency_hz),                      // Hz, 0: none
    NOTCH("vnotch_zero", zero_damping),
    NOTCH("vnotch_damping", damping),
    text_float("voutput_filter", [] { return main_loop.controller.velocity_controller.pid().get_output_filter_frequency(); }, [](float hz) { main_loop.controller.velocity_controller.pid().set_output_filter_frequency(hz); }),
    text_float("iq_filter", [] { return fast_loop.controller.get_current_filter_frequency(); }, [](float hz) { fast_loop.controller.set_current_filter_frequency(hz); }),

    // measured
    FAST_STATUS("ia", measured.i_a),
    FAST_STATUS("ib", measured.i_b),
    FAST_STATUS("ic", measured.i_c),
    FAST_STATUS("id", controller.i_d),
    FAST_STATUS("iq", controller.i_q),
    FAST_STATUS("i0", controller.i_0),
    FAST_STATUS("vd", controller.v_d),
    FAST_STATUS("vq", controller.v_q),
    FAST_STATUS("motor_position", measured.motor_position),
    FAST_STATUS("motor_velocity", measured.motor_velocity),
    READ("ia_bias", fast_loop.sensors.bias[0]),
    READ("ib_bias", fast_loop.sensors.bias[1]),
    READ("ic_bias", fast_loop.sensors.bias[2]),
    READ("vbus", fast_loop.sensors.vbus),
    READ("3v3", v3v3),
    READ("Tmicro", temperature),
    READ("Tboard", board_temperature),
    READ_INT("Tboard_ok", board_temperature_ok),
    READ_INT("Tboard_errors", board_temperature_errors),

    // the motor's temperature, from its resistance
    READ("Tmotor", winding.temperature),
    READ("Tmotor_deviation", winding.deviation()),      // how far off that may be
    READ("current_limit", winding.current_limit(board_temperature)),     // A, at that temperature
    READ("resistance", winding.resistance),             // ohm, of the last probe
    TUNE("resistance_25", winding.resistance_25),
    TUNE("probe_period", winding.probe_period),         // s, 0: on request only
    READ_INT("probes", winding.probes),
    READ_INT("probe_result", winding.result),           // 1 ok, 2 it moved, 3 implausible, 4 switched off
    CALIBRATION_FLOAT("cal_resistance", resistance, RESISTANCE),

    // the encoder and its electrical zero
    READ_INT("menc", fast_loop.get_status().measured.motor_encoder),
    READ_INT("electrical_zero", turn_from_counts(fast_loop.sensors.electrical_zero, BoardEncoder::cpr)),     // 2^32 is a turn of the shaft
    READ_INT("zero_known", zero_known),
    READ_INT("alignments", alignments),
    // from the back emf, anew after every few turns of the motor: electrical degrees that the angle in use
    // is ahead of the right one. The zero is to go up by that for a phase_mode of 1, and down for -1
    READ("zero_error", zero_check.error),
    READ_INT("zero_checks", zero_check.results),
    READ("back_emf", zero_check.back_emf),             // V per rad/s, peak of a phase
    READ("align_difference", align_difference),
    READ_INT("encoder_ok", encoder_ok),
#if BOARD_ENCODER_ICHAUS
    READ_INT("mraw", fast_loop.sensors.encoder.position.raw),
    READ_INT("merr", fast_loop.sensors.encoder.position.errors),
    READ_INT("mwarn", fast_loop.sensors.encoder.position.warnings),
    READ_INT("mcrc_cnt", fast_loop.sensors.encoder.position.crc_errors),
#endif

    // the supervisor: 0 waits for supply, gate driver and encoder, 1 current zero, 2 aligns, 3 runs
    READ_INT("phase", supervisor.phase),
    READ_INT("error", supervisor.error().all),
    READ_INT("fault_phase", supervisor.fault_phase),        // of the last fault, and how long after its start, s
    READ("fault_time", static_cast<float>(supervisor.fault_ticks) / main_loop_frequency_hz),
    READ_INT("mode", main_loop.controller.status.read().flags.mode),
    TUNE("host_timeout", supervisor.host_timeout),      // s, 0: none
    TUNE("align_current", supervisor.align_current),    // A
    READ_INT("record_state", recorder.state),           // 1 waits for an alignment, 2 runs, 3 done
    READ_INT("record_count", recorder.count),
    READ_INT("drv_errors", gate_driver_errors),
    READ_INT("drv_ready", gate_driver_ready),
    READ_INT("drv_failed", gate_driver_failed),         // it did not take its settings: see drv_regs
    READ_INT("drv_fault", gate_driver_fault()),
    READ_INT("drv_status", gate_driver_status),          // of its first fault: status 2 << 16 | status 1
    READ_INT("invalid_command_count", main_loop.controller.invalid_command_count),

    // timing, cpu cycles
    READ_INT("fast_loop_count", fast_loop.count),
    READ_INT("main_loop_count", main_loop.sensors.count),
    READ_INT("t_exec_fastloop", t_exec_fastloop),
    READ_INT("t_exec_fastloop_max", t_exec_fastloop_max),
    READ_INT("t_period_fastloop", t_period_fastloop),
    READ_INT("t_exec_mainloop", t_exec_mainloop),
    READ_INT("t_exec_mainloop_max", t_exec_mainloop_max),
    READ_INT("cpu_frequency", CPU_FREQUENCY_HZ),
    READ_INT("usb_errors", BoardUSBPort::errors),
    READ_INT("usb_resets", BoardUSBPort::resets),
};
#undef TUNE
#undef NOTCH
#undef READ
#undef READ_INT
#undef FAST_STATUS
#undef CALIBRATION_INT
#undef CALIBRATION_FLOAT

struct TextMemory {
    static uint32_t read(uint32_t address, uint8_t* data, uint32_t length) { return memory_read(address, data, length); }
    static uint32_t write(uint32_t address, const uint8_t* data, uint32_t length) { return memory_write(address, data, length); }
};

struct Signal {
    const char* name;
    const void* address;
    char type;                  // as python's struct has them
};
constexpr Signal signal_list[] = {
    {"i_a", &signals.i_a, 'f'},
    {"i_b", &signals.i_b, 'f'},
    {"i_c", &signals.i_c, 'f'},
    {"i_d", &signals.i_d, 'f'},
    {"i_q", &signals.i_q, 'f'},
    {"i_d_desired", &signals.i_d_desired, 'f'},
    {"i_q_desired", &signals.i_q_desired, 'f'},
    {"v_d", &signals.v_d, 'f'},
    {"v_q", &signals.v_q, 'f'},
    {"vbus", &signals.vbus, 'f'},
    {"excitation", &signals.excitation, 'f'},
    {"electrical_position", &signals.electrical_position, 'f'},
    {"encoder", &signals.encoder, 'i'},
    {"frame0", &signals.frame[0], 'I'},
    {"frame1", &signals.frame[1], 'I'},
};

uint32_t address_of(const volatile void* p) { return reinterpret_cast<uint32_t>(p); }

void recorder_describe(TextOut& out) {
    const auto line = [&out](const char* name, const volatile void* address) {
        out.put(name);
        out.put(' ');
        out.put_number(static_cast<int64_t>(address_of(address)));
        out.put(' ');
    };
    const auto block = [&](const char* name, const volatile void* address, uint32_t size) {
        line(name, address);
        out.put_number(static_cast<int64_t>(size / 4));
        out.put('\n');
    };
    block("config", &recorder.config, sizeof(recorder.config));
    block("buffer", recorder.buffer, sizeof(recorder.buffer));
    block("test_signal", &excitation.config, sizeof(excitation.config));
    for (const Signal& signal : signal_list) {
        line(signal.name, signal.address);
        out.put(signal.type);
        out.put('\n');
    }
}

// The fast loop reads the channels, where a fault would end everything: ram only
bool recorder_start() {
    recorder.stop();
    excitation.start();
    return recorder.start([](const volatile void* p) {
        const uint32_t address = address_of(p);
        return (address & 3) == 0 && address >= 0x20000000 && address < address_of(&_estack);
    });
}

// At the start: the first 0.65 s of the alignment, in which its current comes up,
// for a motor that doesn't start
void recorder_wait_for_alignment() {
    recorder.config = {.channels = 6, .decimation = 12, .samples = Recorder::words / 6, .lead = 1, .on_trigger = 1};
    const void* channels[] = {&signals.i_a, &signals.i_b, &signals.i_c, &signals.v_d, &signals.frame[0], &signals.frame[1]};
    for (uint32_t i = 0; i < std::size(channels); i++) recorder.config.address[i] = static_cast<Recorder::Word*>(channels[i]);
    recorder_start();
}

void text_request(const char* request, TextOut& out) {
    static bool bootloader_at_reset;
    const auto is = [request](const char* name) { return std::strcmp(request, name) == 0; };
    const bool motor_off = fast_loop.output.mode == FOCMode::OPEN;
    if (request[0] == '$') {
        gdb_request<TextMemory>(request, out, text_request);
    } else if (is("name") || is("config")) {
        out.put(board_config.name);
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
    } else if (is("align")) {
        supervisor.align_request = true;
        out.put("ok");
    } else if (is("cal_take")) {
        calibration_take();
        out.put("ok");
    } else if (is("drv_regs")) {
        for (uint32_t n = 0; n < std::size(gate_driver_settings); n++) {
            out.put_number(static_cast<int64_t>(drv8323::driver_control_addr + n));
            for (const uint16_t value : {gate_driver_settings[n], gate_driver_registers[n]}) {
                const uint8_t bytes[2] = {static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)};
                out.put(" 0x");
                out.put_hex(bytes, 2);
            }
            out.put('\n');
        }
        for (const float amplifier : gate_driver_amplifiers) {
            out.put_number(amplifier);
            out.put(' ');
        }
        out.put('A');
    } else if (is("probe")) {
        winding.probe_request = true;
        out.put("ok");
    } else if (std::strncmp(request, "resistance_at=", 14) == 0) {
        float at = 0;
        const bool number = text_to_float(request + 14, at);
        NVIC_DisableIRQ(HRTIM1_Master_IRQn);                // the main loop's, which goes on with the estimate
        const bool calibrated = number && at > -40 && at < 150 && has_winding && winding.calibrate(at);
        NVIC_EnableIRQ(HRTIM1_Master_IRQn);
        if (calibrated) {
            calibration_data.resistance = winding.resistance_25;
            calibration_data.valid |= MotorCalibration::RESISTANCE;
            out.put("ok");
        } else {
            out.put("no probe yet, or not a temperature");
        }
    } else if (is("ubsan")) {
        ubsan_text(out);
    } else if (is("ubsan=0")) {
        ubsan_clear();
        out.put("ok");
    } else if (is("ubsan_test")) {
        out.put_number(static_cast<int64_t>(ubsan_self_test(32)));
    } else if (is("recorder")) {
        recorder_describe(out);
    } else if (is("record")) {
        out.put(recorder_start() ? "ok" : "these settings do not work");
    } else if (is("record=0")) {
        recorder.stop();
        out.put("ok");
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
    } else if (is("cal_save") || is("cal_load") || is("cal_erase")) {
        // off, and it stays off until the flash is done
        calibration_busy = motor_off;
        const uint32_t count = main_loop.sensors.count, start = get_clock();
        while (motor_off && main_loop.sensors.count - count < 2 && get_clock() - start < CPU_FREQUENCY_HZ / 1000);
        const bool still_off = motor_off && fast_loop.output.mode == FOCMode::OPEN;
        calibration_request<Calibration>(request, calibration_data, still_off, out);
        if (still_off && is("cal_load")) calibration_apply();
        calibration_busy = false;
    } else {
        text_variable_request(text_variables, request, out);
    }
}

// -------------------------------------------------------------- background

CycleScheduler sched;
volatile uint32_t* const cpu_clock = &DWT->CYCCNT;
volatile bool watchdog_ok = true;

// 10 Hz: the watchdog's condition, the slow readings, the resets
GlobalTask<void, 2, 160> system_task(CycleScheduler& sched) {
    uint32_t ticks = 0, last_fast = 0, last_main = 0;
    while (true) {
        co_await sched.async_delay_us(100'000);
        ticks++;
        const uint32_t fast = fast_loop.count, main = main_loop.sensors.count;
        watchdog_ok = ticks < 10 || (fast != last_fast && main != last_main);
        last_fast = fast;
        last_main = main;

        // the readings of the last tick: they take 12 us. The factory's values are for 3.0 V
        const uint32_t vrefint = adc_read_injected<1>(1), raw = adc_read_injected<1>(0);
        if (vrefint != 0) {
            const float vrefint_cal = *reinterpret_cast<const uint16_t*>(0x1FFF75AA);
            const float t30 = *reinterpret_cast<const uint16_t*>(0x1FFF75A8), t110 = *reinterpret_cast<const uint16_t*>(0x1FFF75CA);
            const float v = 3.0f * vrefint_cal / vrefint;
            if (v > 2.7f && v < 3.7f) v3v3 = v;
            temperature = 30 + 80 * (raw * v3v3 / 3.0f - t30) / (t110 - t30);
        }
        adc_start_injected<1>();

        if (bootloader_request || reset_request) {
            BoardUSBPort::disconnect();                  // and with it the host's commands
            GateDriverIO::enable(false);            // the motor off
            co_await sched.async_delay_us(10'000);
            if (bootloader_request) system_reset_to_bootloader();
            system_reset();
        }
    }
}

// The settings into the gate driver and back: a bit for every register that
// doesn't have its value. 0.4 ms. drv8323::config_async is for a start that comes once.
uint32_t gate_driver_configure() {
    uint32_t errors = 0;
    for (uint32_t n = 0; n < std::size(gate_driver_settings); n++) {
        const uint8_t address = drv8323::driver_control_addr + n;
        drv8323::write<GateDriverIO>(address, gate_driver_settings[n]);
        gate_driver_registers[n] = drv8323::read<GateDriverIO>(address);
        if (gate_driver_registers[n] != gate_driver_settings[n]) errors |= 1u << n;
    }
    return errors;
}

// With the motor off, so without a current
bool amplifiers_at_zero() {
    bool at_zero = true;
    for (int i = 0; i < 3; i++) {
        gate_driver_amplifiers[i] = fast_loop.sensors.zero_reading(i);
        if (fabsf2(gate_driver_amplifiers[i]) > board_config.bias_max + 2) at_zero = false;     // one reading: with its noise
    }
    return at_zero;
}

// The gate driver gets its settings when the bus voltage is there, at the
// start and whenever it comes back: without it they are lost
GlobalTask<void, 3, 200> gate_driver_task(CycleScheduler& sched) {
    uint32_t good = 0;
    if constexpr (!board_config.has_gate_driver) co_return;
    while (true) {
        co_await sched.async_delay_us(10'000);
        const float vbus = fast_loop.sensors.vbus;
        good = vbus > board_config.supervisor.bus_voltage_min ? good + 1 : 0;
        if (gate_driver_ready && vbus < 6) {
            gate_driver_ready = false;
            drv8323::disable<GateDriverIO>();
        }
        // what it says about its first fault, before it is cleared. 0: it can not be read, or has none
        if (gate_driver_ready && gate_driver_fault() && gate_driver_status == 0) gate_driver_status = drv8323::status<GateDriverIO>();
        if (gate_driver_ready && supervisor.driver_clear_request) {
            supervisor.driver_clear_request = false;
            drv8323::clear_faults<board_config.gate_driver, GateDriverIO>();
        }
        if (!gate_driver_ready && !gate_driver_failed && good >= 10) {
            supervisor.driver_clear_request = false;
            vbus_lowest = vbus;
            GateDriverIO::enable(true);
            co_await sched.async_delay_us(10'000);      // its wake up
            // One try. When the settings were not taken something is wrong, which is to be
            // found and not to be covered by another try: an init failure, with the gate
            // driver off until the board is reset. On a board where they can not be read
            // back the amplifiers tell: with a wrong setting they were at 3.0 V once,
            // their zero in the mode for one direction
            gate_driver_errors = gate_driver_configure();
            co_await sched.async_delay_us(2'000);
            if (vbus_lowest < board_config.supervisor.bus_voltage_min) {
                // Its supply went away meanwhile, which is no failure of its: it starts when that is back
                drv8323::disable<GateDriverIO>();
                good = 0;
                continue;
            }
            if (amplifiers_at_zero() && (gate_driver_errors == 0 || !board_config.gate_driver_answers)) {
                gate_driver_ready = true;
            } else {
                drv8323::disable<GateDriverIO>();
                gate_driver_failed = true;
            }
        }
    }
}

// 200 Hz. The colors are the obot_g474's: the mode, and red on a fault, twice as fast
GlobalTask<void, 4, 96> led_task(CycleScheduler& sched) {
    uint32_t phase = 0;
    while (true) {
        co_await sched.async_delay_us(5'000);
        struct Color {
            uint8_t red, green, blue;
        } color{0, 1, 2};                                   // azure: open
        switch (main_loop.controller.status.read().flags.mode) {
            case obot::DAMPED: color = {2, 1, 0}; break;
            case obot::CURRENT: color = {0, 2, 0}; break;
            case obot::POSITION:
            case obot::VELOCITY: color = {0, 0, 2}; break;
            case obot::VOLTAGE: color = {1, 0, 2}; break;
            case obot::PHASE_LOCK: color = {2, 2, 0}; break;
        }
        if (supervisor.fault) color = {2, 0, 0};
        phase = (phase + (supervisor.fault ? 2 : 1)) % 200;
        const float t = phase * (1.f / 200), triangle = t < .5f ? 2 * t : 2 - 2 * t;
        const uint32_t intensity = static_cast<uint32_t>(32767 * triangle * triangle * triangle);
        tim_compare<4, 1>(color.red * intensity);
        tim_compare<4, 2>(color.green * intensity);
        tim_compare<4, 3>(color.blue * intensity);
    }
}

auto text_task_instance = usb_text_task<BoardUSBPort>(sched, usb, text_request, calibration_request_time_us);
auto system_task_instance = system_task(sched);
auto gate_driver_task_instance = gate_driver_task(sched);
auto led_task_instance = led_task(sched);
auto board_temperature_task_instance = board_temperature_task<board_config.temperature_sensor>(sched);

// ------------------------------------------------------------------- start

// The bootloader has started the watchdog
void clock_config() {
    device_rcc_clock_config<board_rcc_clock_init>();
}

void adc_calibrate() {
    CycleScheduler sched;
    auto adc1 = adc_calibrate_async<1>(sched);
    auto adc3 = adc_calibrate_async<3>(sched);
    auto adc4 = adc_calibrate_async<4>(sched);
    auto adc5 = adc_calibrate_async<5>(sched);
    while (!adc1.is_done() || !adc3.is_done() || !adc4.is_done() || !adc5.is_done()) sched.poll();
}

void pin_config() {
    SteadyClock::start();
    device_rcc_config<board_rcc_init>();
    device_pin_config<board_gpio_init>();
    system_serial_number(serial_number);
    device_opamp_config<board_opamp_init>();
    device_adc_config<board_adc_init>();
    adc_calibrate();
    device_tim_config<board_tim_init>();
    Calibration::load(calibration_data);
    calibration_apply();
    encoder_ok = BoardEncoder::init();
    fast_loop.sensors.encoder.start();
    BoardUSBPort::start();
    usb.reset();
    recorder_wait_for_alignment();
    device_hrtim_config<board_hrtim_init>();
    device_irq_config<board_irq_init>(vector_table);   // last: the loops run from here on
    BoardUSBPort::connect();
}

void os_loop() {
    sched.poll();
    if (watchdog_ok) watchdog_kick();
}
