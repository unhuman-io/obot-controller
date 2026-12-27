// Fuzz test of the controllers (control/motor_controller.cppm, supervisor.cppm,
// foc.cppm): a host that sends any bytes as its commands, to a motor that
// turns. Whatever the host sends, the currents and voltages that come out are
// numbers, and within the controllers' limits.
#include <cmath>
#include "fuzz.h"
#include "../motorlib/motor_messages/motor_messages.h"
import control.motor_controller;
import control.supervisor;
import control.foc;
import control.winding;
import control.zero_check;

constexpr float main_dt = 1e-4f, fast_dt = 2e-5f;
constexpr float current_max = 10;
constexpr FOCParam foc_param = {
    .num_poles = 15,
    .pi_d = {.kp = 1.667f, .ki = .02667f, .ki_limit = 5.333f, .command_max = 6.667f},
    .pi_q = {.kp = 1.667f, .ki = .02667f, .ki_limit = 5.333f, .command_max = 6.667f},
    .current_filter_frequency_hz = 20000,
};
// the wheels', with every controller in use
constexpr MotorControllerParam controller_param = {
    .position = {.kp = 200, .ki = 10, .ki_limit = 5, .kd = 4, .command_max = current_max, .velocity_filter_frequency_hz = 400, .output_filter_frequency_hz = 400},
    .position_desired_filter_hz = 100,
    .position_extrapolation_time = 2e-3f,
    .velocity = {.kp = 4, .ki = 200, .ki_limit = 9, .command_max = current_max, .velocity_filter_frequency_hz = 400, .output_filter_frequency_hz = 400},
    .velocity_notch = {.frequency_hz = 190, .zero_damping = .1f, .damping = .5f},
    .acceleration_limit = 100,
    .torque = {.kp = 1, .ki = 10, .ki_limit = 5, .kd = .01f, .command_max = current_max},
    .impedance = {.kp = 10, .kd = .1f, .command_max = 50},
    .rollover = 1000,
};
constexpr SupervisorParam supervisor_param = {
    .bus_voltage_min = 20,
    .bus_voltage_max = 50,
    .zero_time = .01f,
    .align_current = 5,
    .align_time = .02f,
    .host_timeout = .01f,
};

struct Measured {
    uint32_t timestamp = 0;
    float i_a = 0, i_b = 0, i_c = 0;
    float motor_electrical_position = 0, motor_position = 0, motor_velocity = 0;
    int32_t motor_encoder = 0;
};
struct Status {
    struct ExpectedCommand {
        FOCCommand foc;
    };
    struct {
        Measured measured;
        FOCStatus controller;
    } fast_loop;
    struct {
        float output_position = 0, torque = 0;
    } sensors;
};
// what the supervisor lets through
struct Supervised {
    static inline obot::MotorCommand command{};
    static inline uint32_t count = 0;
    static obot::MotorCommand read(uint32_t& count_out) {
        count_out = count;
        return command;
    }
};

static bool number(float f) { return f - f == 0; }

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    FuzzInput input(data, size);
    MotorControllerPolicy<controller_param, main_dt, Supervised> policy;
    Supervisor<supervisor_param, main_dt> supervisor;
    FOC<foc_param, fast_dt> foc;
    Status status;
    SupervisorInput in{.driver_ready = true, .zero_known = true, .bus_voltage = 40};
    Supervised::command = {};
    Supervised::count = 0;
    obot::MotorCommand host;
    std::memset(&host, 0, sizeof(host));        // every byte, also those between its fields
    uint32_t count = 0;
    float position = 0, velocity = 0;
    const bool unsupervised = input.byte() & 1;         // the controllers alone take everything too

    while (!input.empty()) {
        const uint8_t op = input.byte();
        if (op & 1) {                                   // a new command: any bytes, in a mode that the op says
            std::memset(&host, 0, sizeof(host));
            input.bytes(reinterpret_cast<uint8_t*>(&host), sizeof(host));
            if (op & 2) host.mode_desired = op >> 2 & 15;
            if (op & 0x40) {                            // with numbers that are huge but still numbers
                host.current_desired = 3e38f;
                host.position_desired = -3e38f;
                host.velocity_desired = op & 0x80 ? 3e38f : -3e38f;
            }
            count++;
        }
        if (op & 0x10) in.bus_voltage = 40 + (op >> 5) * 3;
        in.driver_fault = (op & 0xE0) == 0xE0 && (op & 8);
        // a motor that turns as its current says, more or less
        const int steps = 1 + (op >> 5);
        for (int n = 0; n < steps; n++) {
            status.fast_loop.measured.timestamp += 17000;
            status.fast_loop.measured.motor_position = position;
            status.fast_loop.measured.motor_electrical_position = position;
            status.fast_loop.measured.motor_velocity = velocity;
            status.fast_loop.measured.motor_encoder = static_cast<int32_t>(position * 1000);
            status.sensors.output_position = position;
            status.sensors.torque = .5f * status.fast_loop.controller.i_q;
            if (unsupervised) {
                Supervised::command = host;
                Supervised::count = count;
            } else {
                Supervised::command = supervisor.update(host, count, in);
                Supervised::count = count;
            }
            const Status::ExpectedCommand command = policy.update(status);
            REQUIRE(number(command.foc.i_q) && number(command.foc.i_d) && number(command.foc.v_q));
            if (command.foc.mode == FOCMode::CURRENT && policy.mode != obot::CURRENT) {
                // from a controller: within its limit, and what the host adds on top
                const float feedforward = policy.mode == obot::IMPEDANCE ? policy.command.impedance.current_desired : policy.command.current_desired;
                // (a small one: next to a large one the float has no digits left for the controller's part)
                REQUIRE(std::fabs(feedforward) > 1000 || std::fabs(command.foc.i_q - feedforward) <= current_max * 1.001f);
            }
            for (int fast = 0; fast < 5; fast++) {
                status.fast_loop.controller = foc.update(command.foc, status.fast_loop.measured);
                const FOCStatus& s = status.fast_loop.controller;
                REQUIRE(number(s.v_a) && number(s.v_b) && number(s.v_c) && number(s.v_d) && number(s.v_q) && number(s.i_d) && number(s.i_q));
                if (command.foc.mode == FOCMode::CURRENT || command.foc.mode == FOCMode::PHASE_LOCK) {
                    REQUIRE(std::fabs(s.v_d) <= 6.667f * 1.001f && (std::fabs(s.v_q - command.foc.v_q) <= 6.667f * 1.001f || !number(s.v_q - command.foc.v_q)));
                }
            }
            // the motor: a current that follows the voltage, and a speed that follows the current, both bounded
            const float i_q = std::fmax(-50.f, std::fmin(50.f, status.fast_loop.controller.v_q * .5f));
            status.fast_loop.measured.i_a = 0;
            status.fast_loop.measured.i_b = i_q * .866f;
            status.fast_loop.measured.i_c = -i_q * .866f;
            velocity = std::fmax(-500.f, std::fmin(500.f, velocity + i_q * .01f));
            position += velocity * main_dt;
            if (position > 1000) position -= 2000;
            if (position < -1000) position += 2000;
        }
    }
    return 0;
}
