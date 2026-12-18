#pragma once
// The motor of the test rack (obot_g474 configuration motor_enc): a small one
// with one pole pair and a quadrature encoder, 5 mOhm shunts. The obot_g474
// firmware has its electrical zero half a turn off, so that a positive current
// turns the motor the other way there: that is why the encoder's sign is the
// opposite here.
#define BOARD_ENCODER_ICHAUS 0
using BoardEncoder = QuadratureEncoder<2048>;

constexpr MotorBoardConfig board_config = {
    .name = "obot3_motor_enc",
    .shunt = .005f,
    .gate_driver_answers = false,           // reads 0 on this board, for the obot_g474 firmware too
    .foc = {
        .num_poles = 1,
        .pi_d = {.kp = 4.667f, .ki = .3333f, .ki_limit = 5.333f, .command_max = 6.667f},
        .pi_q = {.kp = 4.667f, .ki = .3333f, .ki_limit = 5.333f, .command_max = 6.667f},
        .current_filter_frequency_hz = 20000,
    },
    .controller = {
        .position = {.kp = 1, .kd = .01f, .command_max = .7f, .velocity_filter_frequency_hz = 1000},
        .velocity = {.kp = .01f, .ki = 1, .ki_limit = .4f, .command_max = .5f, .output_filter_frequency_hz = 100},
        .acceleration_limit = 1000,
    },
    .supervisor = {
        .align_current = .7f,
        .align_time = 2,
    },
    .encoder_dir = 1,
    .phase_mode = 1,
};
