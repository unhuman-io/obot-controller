// Host test of the control modules, no hardware: control/test/run.sh
// The FOC and the controllers run against simple motor models with the
// tmotor_driver gains.
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <cstdint>
#include <numbers>
#include "../motorlib/motor_messages/motor_messages.h"
import control.motor_controller;
import control.sincos;

static int failures = 0;
#define CHECK(condition, ...) \
    do { \
        const bool ok = (condition); \
        if (!ok) failures++; \
        std::printf("%s  ", ok ? "pass" : "FAIL"); \
        std::printf(__VA_ARGS__); \
        std::printf("\n"); \
    } while (0)

constexpr float fast_dt = 1.f / 50000, main_dt = 1.f / 10000;
constexpr float num_poles = 14;
constexpr FOCParam foc_param = {
    .num_poles = num_poles,
    .pi_d = {.kp = 1.333f, .ki = .06667f, .ki_limit = 6.667f, .command_max = 6.667f},
    .pi_q = {.kp = 1.333f, .ki = .06667f, .ki_limit = 6.667f, .command_max = 6.667f},
    .current_filter_frequency_hz = 40000,
};
constexpr MotorControllerParam controller_param = {
    .position = {.kp = 20, .kd = .2f, .command_max = 3, .velocity_filter_frequency_hz = 200},
    .velocity = {.kp = .2f, .ki = 20, .ki_limit = 3, .command_max = 3, .output_filter_frequency_hz = 200},
    .acceleration_limit = 1000,
};

struct Measured {
    uint32_t timestamp = 0;
    float i_a = 0, i_b = 0, i_c = 0;
    float motor_electrical_position = 0, motor_position = 0, motor_velocity = 0;
    int32_t motor_encoder = 0;
};

// Three phase R-L motor with a rotor: phase voltages in, phase currents and
// position out. Torque is kt * i_q in the rotor frame.
struct Motor {
    static constexpr float R = .5f, L = 200e-6f, kt = .1f, J = 1e-4f, friction = 1e-3f;
    float i_alpha = 0, i_beta = 0, position = 0, velocity = 0, i_q = 0, i_d = 0;
    void step(float v_a, float v_b, float v_c, float dt) {
        const float v_alpha = (2.f / 3) * v_a - (1.f / 3) * v_b - (1.f / 3) * v_c;
        const float v_beta = (v_b - v_c) / std::sqrt(3.f);
        const float angle = position * num_poles;
        const float s = std::sin(angle), c = std::cos(angle);
        // back emf along q, in the same frame convention as the FOC
        const float emf = kt * velocity;
        const float e_alpha = s * emf, e_beta = c * emf;
        i_alpha += dt * (v_alpha - e_alpha - R * i_alpha) / L;
        i_beta += dt * (v_beta - e_beta - R * i_beta) / L;
        i_d = c * i_alpha - s * i_beta;
        i_q = s * i_alpha + c * i_beta;
        velocity += dt * (kt * i_q - friction * velocity) / J;
        position += dt * velocity;
    }
    Measured measure() const {
        Measured m;
        m.i_a = i_alpha;
        m.i_b = -.5f * i_alpha + std::sqrt(3.f) / 2 * i_beta;
        m.i_c = -.5f * i_alpha - std::sqrt(3.f) / 2 * i_beta;
        m.motor_electrical_position = position;
        m.motor_position = position;
        m.motor_velocity = velocity;
        return m;
    }
};

// count: set to another value for a command to count as one that has come in again
struct HostCommand {
    static inline obot::MotorCommand command{};
    static inline uint32_t count = 0;
    static obot::MotorCommand read(uint32_t& count_out) {
        count_out = count;
        return command;
    }
};

// What the loops hand to the controller policy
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

using TestFOC = FOC<foc_param, fast_dt>;
using TestPolicy = MotorControllerPolicy<controller_param, main_dt, HostCommand>;
constexpr MotorControllerParam extrapolating_param = [] {
    MotorControllerParam param = controller_param;
    param.position_extrapolation_time = 2e-3f;
    return param;
}();
using ExtrapolatingPolicy = MotorControllerPolicy<extrapolating_param, main_dt, HostCommand>;

// The two loops against the motor: 5 fast loops per main loop
template <typename Policy = TestPolicy>
struct Rig {
    Motor motor;
    TestFOC foc;
    Policy policy;
    Status status;
    FOCCommand foc_command;
    void run(float seconds) {
        const int steps = seconds / fast_dt;
        for (int i = 0; i < steps; i++) {
            if (i % 5 == 0) {
                status.sensors.torque = Motor::kt * motor.i_q;
                foc_command = policy.update(status).foc;
            }
            status.fast_loop.measured = motor.measure();
            status.fast_loop.controller = foc.update(foc_command, status.fast_loop.measured);
            const FOCStatus& out = status.fast_loop.controller;
            const bool driven = out.mode != FOCMode::OPEN && out.mode != FOCMode::BRAKE;
            motor.step(driven ? out.v_a : 0, driven ? out.v_b : 0, driven ? out.v_c : 0, fast_dt);
        }
    }
};

// A host that sends the position and the velocity of a 1 rad, 2 Hz sine every
// ms, to the main loop at 10 kHz. Returns the largest step of the current
// command from one main loop pass to the next, after the start.
template <typename Policy>
float sine_current_step(float& max_position_error) {
    Rig<Policy> rig;
    HostCommand::command = {};
    HostCommand::command.mode_desired = obot::POSITION;
    const float w = 2 * std::numbers::pi_v<float> * 2;
    float max_step = 0;
    max_position_error = 0;
    for (int i = 0; i < 10000; i++) {   // 1 s of main loop passes
        const float t = i * main_dt;
        if (i % 10 == 0) {
            HostCommand::command.position_desired = std::sin(w * t);
            HostCommand::command.velocity_desired = w * std::cos(w * t);
            HostCommand::count++;
        }
        const float last_i_q = rig.foc_command.i_q;
        rig.run(main_dt);
        if (i > 5000) {
            max_step = std::fmax(max_step, std::fabs(rig.foc_command.i_q - last_i_q));
            max_position_error = std::fmax(max_position_error, std::fabs(rig.motor.position - std::sin(w * (t + main_dt))));
        }
    }
    return max_step;
}

int main() {
    // sincos against libm over several turns
    float max_error = 0;
    for (float x = -20; x < 20; x += .0137f) {
        const Sincos sc = sincos1(x);
        max_error = std::fmax(max_error, std::fabs(sc.sin - std::sin(x)));
        max_error = std::fmax(max_error, std::fabs(sc.cos - std::cos(x)));
    }
    CHECK(max_error < 2e-6f, "sincos max error %g", max_error);

    // filters and limiters
    FirstOrderLowPassFilter filter(main_dt, 100);
    float filtered = 0;
    for (int i = 0; i < 16; i++) filtered = filter.update(1);   // 1.6 ms, a time constant of the 100 Hz filter
    // the notch: its gain at some frequencies against the continuous one, and none of it for a constant
    for (const float frequency : {20.f, 100.f, 190.f, 400.f, 1500.f}) {
        NotchFilter notch(main_dt, {.frequency_hz = 190, .zero_damping = .1f, .damping = .5f});
        double in_phase = 0, quadrature = 0;
        for (int i = 0; i < 20000; i++) {
            const double angle = 2 * std::numbers::pi * frequency * main_dt * i;
            const float out = notch.update(std::sin(angle));
            if (i >= 10000) {
                in_phase += out * std::sin(angle) / 5000;
                quadrature += out * std::cos(angle) / 5000;
            }
        }
        const double r = frequency / 190, gain = std::hypot(1 - r * r, .2 * r) / std::hypot(1 - r * r, r);
        CHECK(std::fabs(std::hypot(in_phase, quadrature) - gain) < .03, "notch at %g Hz: %g, %g", frequency, std::hypot(in_phase, quadrature), gain);
    }
    {
        NotchFilter notch(main_dt, {.frequency_hz = 190, .zero_damping = .1f, .damping = .5f});
        notch.init(3);
        float worst = 0;
        for (int i = 0; i < 1000; i++) worst = std::fmax(worst, std::fabs(notch.update(3) - 3));
        CHECK(worst < 1e-3f, "notch keeps a constant: %g", worst);
        notch.set(main_dt, {});
        CHECK(notch.update(7) == 7, "no notch");
    }
    // the velocity controller's filter is the one that can be tuned
    {
        VelocityController<controller_param, main_dt> controller;
        controller.set_velocity_filter_frequency(100);
        controller.init(0);
        obot::MotorCommand command{};
        float position = 0, out = 0;
        for (int i = 0; i < 16; i++) out = controller.step(command, position += .01f * main_dt);
        VelocityController<controller_param, main_dt> other;
        other.init(0);
        float other_position = 0, other_out = 0;
        for (int i = 0; i < 16; i++) other_out = other.step(command, other_position += .01f * main_dt);
        CHECK(std::fabs(out) < .9f * std::fabs(other_out) && controller.get_velocity_filter_frequency() > 99, "a slower velocity filter: %g, %g", out, other_out);
    }
    // held at less current than it may have: the integral waits there, and the other way is free at once
    {
        PIDController pid(main_dt, {.kp = 4, .ki = 100, .ki_limit = 9, .command_max = 10});
        pid.output_limit_ = 3;
        pid.init(0);
        float out = 0;
        for (int i = 0; i < 10000; i++) out = pid.step(.5f, 0, 0);
        CHECK(out == 3, "limited: %g", out);
        out = pid.step(-.1f, 0, 0);
        CHECK(out < 3 && out > 2, "and it leaves the limit at once: %g", out);
        pid.output_limit_ = control_infinity;
        for (int i = 0; i < 10000; i++) out = pid.step(.5f, 0, 0);
        CHECK(out == 10, "without it: %g", out);
    }
    // left at 20 rad/s and entered again at rest: with nothing of that speed in it
    {
        VelocityController<controller_param, main_dt> controller;
        controller.set_velocity_filter_frequency(100);
        obot::MotorCommand command{};
        command.velocity_desired = 20;
        float position = 0, worst = 0;
        controller.init(0);
        for (int i = 0; i < 1000; i++) controller.step(command, position += 20 * main_dt);
        controller.init(position, 0);
        command.velocity_desired = 0;
        for (int i = 0; i < 100; i++) worst = std::fmax(worst, std::fabs(controller.step(command, position)));
        CHECK(worst < .01f, "velocity controller entered again at rest: %g A", worst);
    }
    {
        NotchFilter notch(main_dt, {.frequency_hz = 190, .zero_damping = -.1f, .damping = .5f});
        CHECK(notch.update(7) == 7, "no notch with zeros on the wrong side");
    }
    CHECK(std::fabs(filtered - (1 - std::exp(-1.f))) < .03f, "first order filter after one time constant %g", filtered);
    RateLimiter limiter(.1f);
    limiter.step(1);
    CHECK(std::fabs(limiter.step(1) - .2f) < 1e-6f, "rate limiter");
    CHECK(wrap1_diff(3.f, -3.f, 3.14159f) < 0, "wrap1_diff across the rollover");

    // latest value hand off
    Latest<FOCStatus> latest;
    FOCStatus value;
    value.v_q = 3;
    latest.write(value);
    value.v_q = 4;
    latest.write(value);
    CHECK(latest.read().v_q == 4, "latest value");
    uint32_t latest_count = 0, latest_count2 = 0;
    latest.read(latest_count);
    latest.read(latest_count2);
    CHECK(latest_count == latest_count2, "latest count: the same for the same value");
    latest.write(value);
    latest.read(latest_count2);
    CHECK(latest_count != latest_count2, "latest count: another for a value written again");

    // open: no voltage whatever the command values
    {
        Rig<> rig;
        HostCommand::command = {};
        HostCommand::command.mode_desired = obot::OPEN;
        HostCommand::command.current_desired = 2;
        rig.run(.05f);
        CHECK(rig.status.fast_loop.controller.mode == FOCMode::OPEN && rig.motor.i_q == 0, "open mode: i_q %g", rig.motor.i_q);
    }

    // current mode: i_q follows, i_d stays at 0, while the motor spins up
    {
        Rig<> rig;
        HostCommand::command = {};
        HostCommand::command.mode_desired = obot::CURRENT;
        HostCommand::command.current_desired = 1;
        rig.run(.05f);
        CHECK(std::fabs(rig.motor.i_q - 1) < .05f, "current mode: i_q %g for 1 A", rig.motor.i_q);
        CHECK(std::fabs(rig.motor.i_d) < .05f, "current mode: i_d %g", rig.motor.i_d);
        CHECK(rig.motor.velocity > 10, "current mode: positive i_q turns the motor forward, %g rad/s", rig.motor.velocity);
        CHECK(std::fabs(rig.status.fast_loop.controller.i_q - rig.motor.i_q) < .05f, "current mode: measured i_q %g", rig.status.fast_loop.controller.i_q);
    }

    // voltage mode: v_q passes through, in the volts of a phase: steady state
    // i_q = (v_q - emf) / R
    {
        Rig<> rig;
        HostCommand::command = {};
        HostCommand::command.mode_desired = obot::VOLTAGE;
        HostCommand::command.voltage.voltage_desired = .1667f;
        rig.run(.004f);
        CHECK(std::fabs(rig.status.fast_loop.controller.v_q - .1667f) < 1e-4f, "voltage mode: v_q %g", rig.status.fast_loop.controller.v_q);
        const float expected = (.1667f - Motor::kt * rig.motor.velocity) / Motor::R;
        CHECK(std::fabs(rig.motor.i_q - expected) < .02f, "voltage mode: i_q %g, expected %g", rig.motor.i_q, expected);
    }

    // the units: the amplitude of the phase voltages is that of v_d, v_q, that
    // of the currents that of i_d, i_q, and the power 3/2 of their product
    {
        FOC<foc_param, fast_dt> foc;
        float v_max = 0, i_max = 0, worst_power = 0;
        for (int n = 0; n < 360; n++) {
            const float angle = n * std::numbers::pi_v<float> / 180;
            Measured m;
            m.motor_electrical_position = angle / num_poles;
            m.i_a = 2 * std::sin(angle);
            m.i_b = 2 * std::sin(angle + 2 * std::numbers::pi_v<float> / 3);
            m.i_c = 2 * std::sin(angle - 2 * std::numbers::pi_v<float> / 3);
            const FOCStatus s = foc.update({.mode = FOCMode::VOLTAGE, .v_q = 3}, m);
            v_max = std::fmax(v_max, std::fabs(s.v_a));
            if (n >= 90) i_max = std::fmax(i_max, std::fabs(s.i_q - 2) + std::fabs(s.i_d));     // behind the current filter
            const float power = s.v_a * m.i_a + s.v_b * m.i_b + s.v_c * m.i_c;
            worst_power = std::fmax(worst_power, std::fabs(power - 1.5f * 3 * 2));
        }
        CHECK(std::fabs(v_max - 3) < 1e-2f, "amplitude of a phase voltage %g for v_q 3", v_max);
        CHECK(i_max < .05f, "i_q of currents with an amplitude of 2: %g off", i_max);
        CHECK(worst_power < 1e-2f, "power of the phases against 3/2 v_q i_q: %g off", worst_power);
    }

    // phase lock: i_d at electrical angle 0 holds the rotor still. In this
    // model, where positive i_q is forward torque, that is half an electrical
    // revolution from the angle's zero: the half revolution that
    // current_direction = 1 adds on the tmotor.
    {
        Rig<> rig;
        rig.motor.position = .1f;
        HostCommand::command = {};
        HostCommand::command.mode_desired = obot::PHASE_LOCK;
        HostCommand::command.current_desired = 2;
        rig.run(1);
        const float electrical = std::remainder(rig.motor.position * num_poles, 2 * 3.14159265f);
        CHECK(std::fabs(std::fabs(electrical) - 3.14159265f) < .1f && std::fabs(rig.motor.velocity) < 1,    // lightly damped: still settling
              "phase lock: rotor at electrical angle %g, %g rad/s", electrical, rig.motor.velocity);
        CHECK(std::fabs(rig.status.fast_loop.controller.i_d - 2) < .1f, "phase lock: i_d %g for 2 A at angle 0", rig.status.fast_loop.controller.i_d);
    }

    // position mode: settles on the target
    {
        Rig<> rig;
        HostCommand::command = {};
        HostCommand::command.mode_desired = obot::POSITION;
        HostCommand::command.position_desired = 1;
        rig.run(1);
        CHECK(std::fabs(rig.motor.position - 1) < .02f, "position mode: %g for 1 rad", rig.motor.position);
        CHECK(std::fabs(rig.motor.velocity) < .1f, "position mode: at rest, %g rad/s", rig.motor.velocity);
    }

    // a trajectory from a host that is slower than the main loop: without
    // extrapolation every command is a step in the current, of kp * velocity * 1 ms
    {
        float error_hold, error_extrapolated;
        const float step_hold = sine_current_step<TestPolicy>(error_hold);
        const float step_extrapolated = sine_current_step<ExtrapolatingPolicy>(error_extrapolated);
        CHECK(step_hold > .1f, "trajectory at 1 kHz, position held: current steps of %g A", step_hold);
        // what is left is the step of the desired velocity through kd
        CHECK(step_extrapolated < .2f * step_hold, "trajectory at 1 kHz, position extrapolated: current steps of %g A", step_extrapolated);
        CHECK(error_extrapolated <= error_hold, "trajectory at 1 kHz: position error %g rad extrapolated, %g held", error_extrapolated, error_hold);
    }

    // the extrapolation ends: a command that comes once moves on for 2 ms
    {
        Rig<> hold;
        Rig<ExtrapolatingPolicy> extrapolating;
        HostCommand::command = {};
        HostCommand::command.mode_desired = obot::POSITION;
        HostCommand::command.position_desired = 1;
        HostCommand::command.velocity_desired = 5;
        HostCommand::count++;
        hold.run(1);
        extrapolating.run(1);
        const float moved = extrapolating.motor.position - hold.motor.position;
        CHECK(std::fabs(moved - 5 * 2e-3f) < 1e-3f, "one command with 5 rad/s: %g rad further with 2 ms of extrapolation", moved);
    }

    // velocity mode
    {
        Rig<> rig;
        HostCommand::command = {};
        HostCommand::command.mode_desired = obot::VELOCITY;
        HostCommand::command.velocity_desired = 20;
        rig.run(1);
        CHECK(std::fabs(rig.motor.velocity - 20) < .5f, "velocity mode: %g for 20 rad/s", rig.motor.velocity);
    }

    // a command with a non finite value is dropped, the previous one stays
    {
        Rig<> rig;
        HostCommand::command = {};
        HostCommand::command.mode_desired = obot::CURRENT;
        HostCommand::command.current_desired = .5f;
        rig.run(.02f);
        HostCommand::command.current_desired = NAN;
        rig.run(.02f);
        CHECK(std::fabs(rig.motor.i_q - .5f) < .05f && rig.policy.invalid_command_count > 0, "invalid command dropped: i_q %g", rig.motor.i_q);
    }

    // back to open from a driven mode
    {
        Rig<> rig;
        HostCommand::command = {};
        HostCommand::command.mode_desired = obot::CURRENT;
        HostCommand::command.current_desired = 1;
        rig.run(.01f);
        HostCommand::command.mode_desired = obot::OPEN;
        rig.run(.01f);
        CHECK(rig.status.fast_loop.controller.mode == FOCMode::OPEN, "current to open");
        CHECK(rig.policy.status.read().flags.mode == obot::OPEN, "host status mode");
    }

    std::printf("%d failed\n", failures);
    return failures != 0;
}
