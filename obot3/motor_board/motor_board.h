#pragma once
#include <cstring>
#include <cmath>
#include <cstdint>
#include <numbers>
#include "../motorlib/task.h"   // device header first: the device.* modules carry it in their global module fragment
#include "../motorlib/motor_messages/motor_messages.h"
#include "spi_bus.h"
import device.rcc_init;
import device.gpio_init;
import device.hrtim_init;
import device.adc_init;
import device.opamp_init;
import device.tim_init;
import device.irq_init;
import device.flash;
import device.system;
import device.usb;
import drivers.drv8323;
import usb.device;
import calibration;
import encoder.ichaus;
import control.motor_controller;
import control.supervisor;
import control.winding;
import control.zero_check;
import control.clock;
#include "board_temperature.h"

// The obot_g474 motor board (motor and motor_molex, R and MR revisions): what
// is the same for every motor on it. What is not is in the board_config.h of
// the configuration:
//
//   MotorBoardConfig board_config   the values below
//   BoardEncoder                    the motor encoder, one of encoders.h
//
//   PWM           HRTIM timers D, F and E, 50 kHz, through the DRV8323S on SPI1
//   currents      low side shunts and the driver's amplifiers to ADC3, 4 and 5
//   bus voltage   PA3 to ADC1
//   host          USB
//   led           TIM4

struct MotorBoardConfig {
    const char* name;                       // what motor_util lists
    float shunt;                            // ohm
    drv8323::Init gate_driver{
        .high_side_source_current = drv8323::SourceCurrent::MA_1000,
        .high_side_sink_current = drv8323::SinkCurrent::MA_2000,
        .cycle_by_cycle = drv8323::Enable::DISABLED,
        .drive_time = drv8323::DriveTime::NS_4000,
        .low_side_source_current = drv8323::SourceCurrent::MA_190,
        .low_side_sink_current = drv8323::SinkCurrent::MA_2000,
        .ocp_retry = drv8323::OCPRetry::MS_4,
        .dead_time = drv8323::DeadTime::NS_50,
        .ocp_mode = drv8323::OCPMode::LATCHED,
        .ocp_deglitch = drv8323::OCPDeglitch::US_2,
        .vds_level = drv8323::VDSLevel::V_0_06,
        .csa_gain = drv8323::CSAGain::X10,
        .sense_level = drv8323::SenseLevel::V_0_25,
    };
    bool has_gate_driver = true;            // false: a board without one, whose pins may be something else
    bool gate_driver_answers = true;        // false: a board whose gate driver can not be read, so its settings are not checked
    float bias_max = 5;                     // A: a current sensor whose zero is farther off than this is broken
    float current_max = 0;                  // A, a phase above this in two readings in a row is a fault. 0: none
    FOCParam foc{};
    MotorControllerParam controller{};      // its rollover is the encoder's
    SupervisorParam supervisor{};
    WindingParam winding{};                 // for the motor's temperature, without a resistance there is none
    float inductance = 0;                   // H of a phase, for the check of the electrical zero with the back emf. 0: none
    BoardTemperatureSensor temperature_sensor = BoardTemperatureSensor::NONE;       // by the board's revision
    int8_t encoder_dir = 1;                 // sign of the motor position against the encoder's
    int8_t phase_mode = 1;                  // -1: two motor wires swapped
    float current_gain[3] = {1, 1, 1};      // what corrects the nominal gain of each current sensor
};

constexpr uint32_t pwm_frequency_hz = 50'000;
constexpr uint32_t main_loop_frequency_hz = 10'000;

#include "control/recorder.h"
#include "encoders.h"
#include "board_config.h"

// ---------------------------------------------------------------- i/o config

constexpr auto board_rcc_clock_init = RCCClockInit{};       // 170 MHz from the 24 MHz crystal
constexpr auto board_rcc_init = RCCInit{
    .dmamux1 = RCCEnable::ENABLED,
    .dma1 = RCCEnable::ENABLED,
    .adc345 = RCCEnable::ENABLED,
    .adc12 = RCCEnable::ENABLED,
    .gpiod = RCCEnable::ENABLED,
    .gpioc = RCCEnable::ENABLED,
    .gpiob = RCCEnable::ENABLED,
    .gpioa = RCCEnable::ENABLED,
    .usb = RCCEnable::ENABLED,
    .i2c1 = RCCEnable::ENABLED,
    .spi3 = RCCEnable::ENABLED,
    .crs = RCCEnable::ENABLED,
    .tim4 = RCCEnable::ENABLED,
    .tim2 = RCCEnable::ENABLED,
    .hrtim1 = RCCEnable::ENABLED,
    .spi1 = RCCEnable::ENABLED,
    .syscfg = RCCEnable::ENABLED};

constexpr auto alternate_pin = []<std::size_t N>(auto& pin, GPIOAF af, const char (&function)[N], GPIOSpeed speed = GPIOSpeed::VERY_HIGH) consteval {
    pin.mode = GPIOMode::ALTERNATE;
    pin.speed = speed;
    pin.af = af;
    pin.pullupd = GPIOPullUpD::NO_PULL;
    pin.function = function;
};
constexpr auto output_pin = []<std::size_t N>(auto& pin, GPIOSet level, const char (&function)[N]) consteval {
    pin.mode = GPIOMode::OUTPUT;
    pin.bsrr = level;
    pin.function = function;
};

// Pins that are not mentioned stay analog, the USB's, PA11 and PA12, among them
constexpr auto board_gpio_init = []() consteval {
    GPIOInit init = get_default_gpio_init();

    alternate_pin(init.b[14], GPIOAF::AF13, "hrtim1 chd1");
    alternate_pin(init.b[15], GPIOAF::AF13, "hrtim1 chd2");
    alternate_pin(init.c[6], GPIOAF::AF13, "hrtim1 chf1");
    alternate_pin(init.c[7], GPIOAF::AF13, "hrtim1 chf2");
    alternate_pin(init.c[8], GPIOAF::AF3, "hrtim1 che1");
    alternate_pin(init.c[9], GPIOAF::AF3, "hrtim1 che2");

    alternate_pin(init.a[5], GPIOAF::AF5, "spi1 clk", GPIOSpeed::MEDIUM);
    alternate_pin(init.a[6], GPIOAF::AF5, "spi1 hido", GPIOSpeed::MEDIUM);
    alternate_pin(init.a[7], GPIOAF::AF5, "spi1 hodi", GPIOSpeed::MEDIUM);
    init.a[6].pullupd = GPIOPullUpD::PULL_UP;           // the driver's output is open drain
    output_pin(init.a[4], GPIOSet::SET, "spi1 cs drv8323s");
    output_pin(init.c[13], GPIOSet::RESET, "drv enable");
    init.c[14].mode = GPIOMode::INPUT;
    init.c[14].pullupd = GPIOPullUpD::PULL_UP;
    init.c[14].function = "drv fault, active low";
    if constexpr (board_config.temperature_sensor != BoardTemperatureSensor::NONE) {
        alternate_pin(init.a[15], GPIOAF::AF4, "i2c1 scl", GPIOSpeed::LOW);
        alternate_pin(init.b[9], GPIOAF::AF4, "i2c1 sda", GPIOSpeed::LOW);
        init.a[15].pullupd = init.b[9].pullupd = GPIOPullUpD::PULL_UP;
        init.a[15].otype = init.b[9].otype = GPIOOType::OPEN_DRAIN;
    }
    output_pin(init.c[4], GPIOSet::SET, "spi1 cs bmi270");      // not used: parked high
    output_pin(init.c[3], GPIOSet::SET, "spi1 cs 2");

    alternate_pin(init.b[6], GPIOAF::AF2, "tim4 ch1 led r");
    alternate_pin(init.b[7], GPIOAF::AF2, "tim4 ch2 led g");
    alternate_pin(init.b[8], GPIOAF::AF2, "tim4 ch3 led b");

    init.b[13].function = "ia, opamp3 vinp1";
    init.b[12].function = "ib, opamp6 vinp0";
    init.b[11].function = "ic, opamp4 vinp2";
    init.a[3].function = "vbus, opamp1 vinp1";
    BoardEncoder::pins(init);
    return init;
}();

constexpr auto board_opamp_init = []() consteval {
    constexpr auto follower = [](OPAMPInput input) consteval {
        return OPAMPAmplifierInit{
            .enable = OPAMPEnable::ENABLED,
            .input = input,
            .mode = OPAMPMode::FOLLOWER,
            .high_speed = OPAMPEnable::ENABLED,
            .internal_output = OPAMPEnable::ENABLED,
        };
    };
    return OPAMPInit{
        .opamp1 = follower(OPAMPInput::VINP1),   // PA3 vbus  -> ADC1 IN13
        .opamp3 = follower(OPAMPInput::VINP1),   // PB13 ia   -> ADC3 IN13
        .opamp4 = follower(OPAMPInput::VINP2),   // PB11 ic   -> ADC5 IN5
        .opamp6 = follower(OPAMPInput::VINP0),   // PB12 ib   -> ADC4 IN17
    };
}();

// As in tmotor_driver.cppm, where it is explained: center aligned pwm on D, F
// and E with the crest in the middle of the on time, ADC trigger 1 in the
// middle of the off time for the currents, trigger 3 at the crest for the
// sensors' zero, and the master timer for the main loop
constexpr uint16_t pwm_period = hrtim_period(pwm_frequency_hz, 0, HRTIMMode::CENTER_ALIGNED);
constexpr uint16_t adc_trigger_offset = 64;
constexpr uint16_t deadtime_ticks = 68;             // 50 ns
constexpr uint8_t master_prescaler = 7;
constexpr auto board_hrtim_init = []() consteval {
    const HRTIMTimerInit pwm = {
        .enable = HRTIMEnable::ENABLED,
        .mode = HRTIMMode::CENTER_ALIGNED,
        .rollover = HRTIMRollover::VALLEY,
        .continuous = HRTIMEnable::ENABLED,
        .preload = HRTIMEnable::ENABLED,
        .update_on_reset = HRTIMEnable::ENABLED,
        .period = pwm_period,
        .cmp1 = static_cast<uint16_t>(pwm_period / 2),
        .out1_set = HRTIMEvent::CMP1,
        .deadtime = HRTIMEnable::ENABLED,
        .deadtime_rising = deadtime_ticks,
        .deadtime_falling = deadtime_ticks,
    };
    HRTIMInit init{};
    init.d = pwm;
    init.e = pwm;
    init.f = pwm;
    init.f.adc_rollover = HRTIMRollover::CREST;
    init.f.cmp3 = pwm_period - adc_trigger_offset - 1;
    init.f.cmp4 = adc_trigger_offset;
    init.adc_trigger1 = HRTIMADCTrigger::TIMF_CMP4;
    init.adc_trigger3 = HRTIMADCTrigger::TIMF_CMP3;
    init.master = {
        .enable = HRTIMEnable::ENABLED,
        .prescaler = master_prescaler,
        .continuous = HRTIMEnable::ENABLED,
        .preload = HRTIMEnable::ENABLED,
        .update_on_period = HRTIMEnable::ENABLED,
        .cmp1_interrupt = HRTIMEnable::ENABLED,
        .period = hrtim_period(main_loop_frequency_hz, master_prescaler),
        .cmp1 = 400,
        .sync_out = HRTIMSyncOut::POSITIVE_PULSE,
        .sync_source = HRTIMSyncSource::MASTER_START,
    };
    return init;
}();

//         regular, at the crest    injected, in the middle of the off time
//   ADC1  IN13 vbus, by trigger 1  by software: IN16 temperature, IN18 vrefint
//   ADC3  IN13 ia                  IN13 ia, twice: the first counts (errata)
//   ADC4  IN17 ib                  IN17 ib
//   ADC5  IN5 ic                   IN5 ic. Its end is the fast loop's interrupt
constexpr auto board_adc_init = []() consteval {
    constexpr auto converter = []() consteval {
        return ADCConverterInit{
            .enable = ADCEnable::ENABLED,
            .clock = ADCClock::HCLK_DIV4,
            .vrefint = ADCEnable::ENABLED,
            .overwrite = ADCEnable::ENABLED,
        };
    };
    constexpr auto current_sense = [converter](uint8_t channel) consteval {
        ADCConverterInit c = converter();
        c.trigger = ADCTrigger::HRTIM_TRG3;
        c.trigger_edge = ADCTriggerEdge::RISING;
        c.sequence[0] = channel;
        c.injected_trigger = ADCInjectedTrigger::ADC345_HRTIM_TRG1;
        c.injected_trigger_edge = ADCTriggerEdge::RISING;
        c.injected_sequence_length = 2;
        c.injected_sequence[0] = channel;
        c.injected_sequence[1] = channel;
        c.sample_time[channel] = ADCSampleTime::CYCLES_12_5;
        return c;
    };
    ADCInit init{};
    init.adc1 = converter();
    init.adc1.temperature_sensor = ADCEnable::ENABLED;
    init.adc1.trigger = ADCTrigger::HRTIM_TRG1;
    init.adc1.trigger_edge = ADCTriggerEdge::RISING;
    init.adc1.sequence[0] = 13;
    init.adc1.sample_time[13] = ADCSampleTime::CYCLES_12_5;
    init.adc1.injected_sequence_length = 2;
    init.adc1.injected_sequence[0] = 16;
    init.adc1.injected_sequence[1] = 18;
    init.adc1.sample_time[16] = ADCSampleTime::CYCLES_247_5;
    init.adc1.sample_time[18] = ADCSampleTime::CYCLES_247_5;
    init.adc3 = current_sense(13);
    init.adc4 = current_sense(17);
    init.adc5 = current_sense(5);
    init.adc5.injected_end_of_sequence_interrupt = ADCEnable::ENABLED;
    return init;
}();

constexpr auto board_tim_init = []() consteval {
    constexpr TIMChannelInit led = {
        .output = TIMEnable::ENABLED,
        .mode = TIMChannelMode::PWM1,
        .preload = TIMEnable::ENABLED,
    };
    return TIMInit{.tim4 = {.enable = TIMEnable::ENABLED, .ch1 = led, .ch2 = led, .ch3 = led}};
}();

// ------------------------------------------------------------- gate driver
// On SPI1 alone: 16 bit frames at pclk / 256 = 664 kHz, sampled on the falling edge

struct GateDriverIO {
    static void wait_ns_400() {
        // 590 ns at the least. With an empty asm instead of the nop llvm leaves nothing of
        // this, and the driver now and then took a wrong setting
        for (int i = 0; i < 100; i++) __asm__ volatile("nop");
    }
    static void transfer_start(uint16_t word) {
        SPI1->CR2 = 15 << SPI_CR2_DS_Pos;
        SPI1->CR1 = SPI_CR1_MSTR | SPI_CR1_SSI | SPI_CR1_SSM | SPI_CR1_SPE | 7 << SPI_CR1_BR_Pos | SPI_CR1_CPHA;
        gpio_clear(gpio_port<'A'>(), 4);
        wait_ns_400();
        SPI1->DR = word;
    }
    static bool transfer_ready() { return (SPI1->SR & SPI_SR_RXNE) != 0; }
    static uint16_t transfer_end() {
        const uint16_t reply = SPI1->DR;
        wait_ns_400();
        gpio_set(gpio_port<'A'>(), 4);
        wait_ns_400();
        return reply;
    }
    static uint16_t transfer(uint16_t word) {
        transfer_start(word);
        while (!transfer_ready());
        return transfer_end();
    }
    struct Reply {
        CycleScheduler& sched;
        bool await_ready() const { return transfer_ready(); }
        void await_suspend(std::coroutine_handle<> h) { sched.when(transfer_ready).await_suspend(h); }
        uint16_t await_resume() const { return transfer_end(); }
    };
    static Reply transfer_async(CycleScheduler& sched, uint16_t word) {
        transfer_start(word);
        return Reply{sched};
    }
    static void enable(bool on) {
        if constexpr (!board_config.has_gate_driver) return;
        if (on) gpio_set(gpio_port<'C'>(), 13);
        else gpio_clear(gpio_port<'C'>(), 13);
    }
};
inline constinit volatile uint32_t gate_driver_errors = ~0u;    // a bit for every register that did not take its value, 0: configured
inline constinit volatile uint32_t gate_driver_status = 0;
inline constinit volatile bool gate_driver_failed = false;       // it did not take its settings: off until the board is reset
inline constexpr uint16_t gate_driver_settings[] = {drv8323::get_reg(board_config.gate_driver, 0), drv8323::get_reg(board_config.gate_driver, 1),
                                                    drv8323::get_reg(board_config.gate_driver, 2), drv8323::get_reg(board_config.gate_driver, 3),
                                                    drv8323::get_reg(board_config.gate_driver, 4)};
inline constinit uint16_t gate_driver_registers[5] = {};        // what was read back of its control registers
inline constinit float gate_driver_amplifiers[3] = {};          // A, what they said without a current right after that
inline constinit volatile bool gate_driver_ready = false;       // and the outputs may be on
inline bool gate_driver_fault() { return !gpio_read(gpio_port<'C'>(), 14); }

// ---------------------------------------------------------------- fast loop

struct BoardMeasurement {
    uint32_t timestamp = 0;                 // cpu cycles
    float i_a = 0, i_b = 0, i_c = 0;        // A
    float vbus = 0;                         // V
    int32_t motor_encoder = 0;              // counts
    float motor_electrical_position = 0;    // rad at the motor, from the electrical zero
    float motor_position = 0;               // rad
    float motor_velocity = 0;               // rad/s
};

// What the recorder can have besides every other static variable: the fast
// loop's values of one pwm period, kept up to date while it runs
struct BoardSignals {
    float i_a, i_b, i_c;                    // A, as measured
    float i_d, i_q;                         // peak A of a phase, behind the current filter
    float i_d_desired, i_q_desired;         // A, with the test signal
    float v_d, v_q;                         // peak V of a phase, of the pwm period after the next edge
    float vbus;                             // V
    float excitation;                       // the test signal
    float electrical_position;              // rad at the motor
    int32_t encoder;                        // counts, wraps
    uint32_t frame[2];                      // of the encoder, as it came, and in the last byte 1 if it was not taken
};
inline BoardSignals signals;
inline constinit Recorder recorder{};
inline constinit Excitation excitation{};

// The current controller, with the test signal on top of its command
struct BoardCurrentController : FOC<board_config.foc, 1.f / pwm_frequency_hz> {
    FOCStatus update(FOCCommand command, const BoardMeasurement& measured) {
        float e = 0;
        if (recorder.running() && command.mode == FOCMode::CURRENT) {
            switch (excitation.config.axis) {
                case Excitation::I_D: command.i_d += e = excitation.step(); break;
                case Excitation::I_Q: command.i_q += e = excitation.step(); break;
                case Excitation::V_Q: command.v_q += e = excitation.step(); break;
            }
        }
        signals.excitation = e;
        return FOC::update(command, measured);
    }
};

struct BoardFastLoopSensors {
    static constexpr float adc_gain = -3.3f / 4096 / (board_config.shunt * drv8323::csa_gain(board_config.gate_driver));   // A per count from mid scale
    static constexpr int32_t cpr = BoardEncoder::cpr, rollover = BoardEncoder::rollover;    // the position wraps at +-rollover counts
    static constexpr float rad_per_count = 2 * std::numbers::pi_v<float> / cpr;
    static constexpr float gain[3] = {adc_gain * board_config.current_gain[0], adc_gain * board_config.current_gain[1], adc_gain * board_config.current_gain[2]};
    static constexpr int32_t dir = board_config.encoder_dir, phase_mode = board_config.phase_mode;
    // half an electrical revolution lies between where a positive phase lock current holds the rotor and the zero
    static constexpr int32_t electrical_zero_offset = cpr / static_cast<int32_t>(board_config.foc.num_poles) / 2;

    BoardMeasurement update() {
        // First of all: the frame is to be over when the pwm switches, 5 us after the
        // middle of the off time and earlier with much voltage on the motor. The right
        // wheel's iC-PZ misses the frames that an edge falls into
        const int32_t difference = encoder.next();
        BoardMeasurement m;
        m.timestamp = get_clock();
        m.i_a = gain[0] * (static_cast<int32_t>(adc_read_injected<3>(0)) - 2048) - bias[0];
        m.i_b = gain[1] * (static_cast<int32_t>(adc_read_injected<4>(0)) - 2048) - bias[1];
        m.i_c = gain[2] * (static_cast<int32_t>(adc_read_injected<5>(0)) - 2048) - bias[2];
        m.vbus = vbus;
        if constexpr (board_config.current_max > 0) {
            const bool over = fabsf2(m.i_a) > board_config.current_max || fabsf2(m.i_b) > board_config.current_max || fabsf2(m.i_c) > board_config.current_max;
            if (over && was_over) overcurrent = true;
            was_over = over;
        }

        wrapped = wrap1(wrapped + difference, rollover);
        m.motor_encoder = wrapped;
        m.motor_position = dir * rad_per_count * wrap1(wrapped - position_zero, rollover);
        m.motor_velocity = dir * rad_per_count * pwm_frequency_hz * difference;
        m.motor_electrical_position = phase_mode * rad_per_count * (wrapped - electrical_zero - electrical_zero_offset);
        return m;
    }
    void feedback(const FOCStatus& foc) {
        const bool align = foc.mode == FOCMode::PHASE_LOCK;
        if (align) electrical_zero = wrapped;
        if (align && !was_align) recorder.trigger();
        if (recorder.running()) encoder.last_reading(signals.frame);
        was_align = align;
    }
    // A and from the readings at the crest, where no current flows through the shunts
    float zero_reading(int phase) const {
        const uint32_t counts = phase == 0 ? adc_read<3>() : phase == 1 ? adc_read<4>()
                                                                        : adc_read<5>();
        return gain[phase] * (static_cast<int32_t>(counts) - 2048);
    }

    BoardEncoder encoder{};
    bool was_align = false, was_over = false;
    volatile bool overcurrent = false;
    int32_t wrapped = 0;
    // from the board's calibration, or measured at the start
    float bias[3] = {};
    int32_t electrical_zero = 0, position_zero = 0;
    float vbus = 24;                                // filtered, by the main loop
};

inline void board_signals_update(const FOCStatus& foc, const BoardMeasurement& m) {
    auto& s = signals;
    s.i_a = m.i_a;
    s.i_b = m.i_b;
    s.i_c = m.i_c;
    s.i_d = foc.i_d;
    s.i_q = foc.i_q;
    s.i_d_desired = foc.i_d_desired;
    s.i_q_desired = foc.i_q_desired;
    s.v_d = foc.v_d;
    s.v_q = foc.v_q;
    s.vbus = m.vbus;
    s.electrical_position = m.motor_electrical_position;
    s.encoder = m.motor_encoder;
}

struct BoardPWM {
    static constexpr float period = pwm_period;
    static constexpr float min_pulse_ticks = 2 * 1000 * 1.36f;      // 1 us, both edges
    static constexpr float pwm_min = min_pulse_ticks, pwm_max = period - min_pulse_ticks;
    static constexpr HRTIMTimer phase_a = HRTIMTimer::D, phase_b = HRTIMTimer::F, phase_c = HRTIMTimer::E;
    static constexpr uint32_t high_sides = hrtim_output_mask(phase_a, true, false) | hrtim_output_mask(phase_b, true, false) |
                                           hrtim_output_mask(phase_c, true, false);
    static constexpr uint32_t low_sides = hrtim_output_mask(phase_a, false, true) | hrtim_output_mask(phase_b, false, true) |
                                          hrtim_output_mask(phase_c, false, true);

    void update(const FOCStatus& foc, const BoardMeasurement& measured) {
        if (recorder.active()) board_signals_update(foc, measured);
        const FOCMode wanted = gate_driver_ready ? foc.mode : FOCMode::OPEN;
        if (wanted != mode) set_mode(wanted);
        // none in the period in which the outputs begin
        const float v_to_pwm = start != 0 ? 0 : period / (measured.vbus > 7 ? measured.vbus : 7);
        hrtim_compare1(phase_a, fsat2(foc.v_a * v_to_pwm + period / 2, pwm_min, pwm_max));
        hrtim_compare1(phase_b, fsat2(foc.v_b * v_to_pwm + period / 2, pwm_min, pwm_max));
        hrtim_compare1(phase_c, fsat2(foc.v_c * v_to_pwm + period / 2, pwm_min, pwm_max));
    }

    void set_mode(FOCMode new_mode) {
        const bool was_pwm = mode != FOCMode::OPEN && mode != FOCMode::BRAKE;
        switch (new_mode) {
            case FOCMode::OPEN:
                hrtim_output_disable(high_sides | low_sides);
                break;
            case FOCMode::BRAKE:
                hrtim_output_disable(high_sides);
                hrtim_output_enable(low_sides);
                hrtim_update_disable();
                for (HRTIMTimer timer : {phase_a, phase_b, phase_c}) {
                    hrtim_output1_events(timer, HRTIMEvent::NONE, HRTIMEvent::SOFTWARE);    // high side inactive: low side on
                }
                hrtim_update_enable();
                break;
            default:    // pwm
                if (was_pwm) break;             // the outputs are on already
                hrtim_update_disable();
                for (HRTIMTimer timer : {phase_a, phase_b, phase_c}) {
                    hrtim_output1_events(timer, HRTIMEvent::CMP1, HRTIMEvent::NONE);
                }
                hrtim_update_enable();
                // Not now, some 12 us into the period, where a phase could begin with any
                // piece of a pulse: the next period begins in the middle of the low sides' time
                start = high_sides | low_sides;
                break;
        }
        if (new_mode == FOCMode::OPEN || new_mode == FOCMode::BRAKE) start = 0;
        mode = new_mode;
    }
    // First in the fast loop, 2 us after the middle of the low sides' time. The
    // compare values are still those of the last pass: without a voltage the same on
    // all phases, which are low together for the first 3 us and then switch together.
    void period_begin() {
        if (start != 0) {
            hrtim_output_enable(start);
            start = 0;
        }
    }
    uint32_t start = 0;                             // outputs that wait for the next period

    volatile FOCMode mode = FOCMode::OPEN;
};
