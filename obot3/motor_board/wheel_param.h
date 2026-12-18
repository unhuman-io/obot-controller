#pragma once
// What the two wheels have in common: the motor, and the values of
// obot_g474/param/param_obot_g474_motor_wheel*.c. A positive velocity drives
// the robot forward on both sides.
constexpr MotorBoardConfig wheel_config(const char* name, float shunt, drv8323::CSAGain gain) {
    MotorBoardConfig c{.name = name, .shunt = shunt};
    c.gate_driver.csa_gain = gain;
    c.current_max = 25;
    c.foc = {
        .num_poles = 15,
        // half of the obot_g474's: the current sensors' noise comes out as half the voltage
        .pi_d = {.kp = 2.5f, .ki = .1f, .ki_limit = 8, .command_max = 10},
        .pi_q = {.kp = 2.5f, .ki = .1f, .ki_limit = 8, .command_max = 10},
        .current_filter_frequency_hz = 20000,
    };
    c.controller = {
        .position = {.kp = 200, .kd = 4, .command_max = 5, .velocity_filter_frequency_hz = 400},
        .velocity = {.kp = 4, .ki = 200, .ki_limit = 4, .command_max = 5, .velocity_filter_frequency_hz = 400, .output_filter_frequency_hz = 400},
        // rad/s^2. Out of the way: obot-rtd limits how fast the speed that it sends changes
        .acceleration_limit = 100,
    };
    c.supervisor = {
        .align_current = 5,
        .align_time = 2,
        .host_timeout = .2f,        // obot-rtd sends a command every ms
    };
    return c;
}
