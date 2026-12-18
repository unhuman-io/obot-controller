#pragma once
#include "../wheel_param.h"

// The left wheel: board motor_molex MR2, 0.5 mOhm shunts at a gain of 40, which
// is 0.04 A per count and +-80 A, with an iC-MU
#define BOARD_ENCODER_ICHAUS 1
using BoardEncoder = IcHausEncoder<IcHausType::MU, 'D', 2>;

constexpr MotorBoardConfig board_config = [] {
    MotorBoardConfig c = wheel_config("wl", .0005f, drv8323::CSAGain::X40);
    c.encoder_dir = -1;
    c.phase_mode = -1;
    c.temperature_sensor = BoardTemperatureSensor::MAX31889;
    // Its iC-MU is noisier than the right wheel's encoder: slower filters. On the floor, next to the
    // notch, they more than halve the noise that is left, and the stiffness stays
    c.controller.velocity.velocity_filter_frequency_hz = 200;
    c.controller.velocity.output_filter_frequency_hz = 200;
    // .1561 ohm after hours without current, taken as 22 deg C: 4 deg C of doubt about that room
    // are as much in every temperature. resistance_at=<deg C> and cal_save put a better one
    // into the board's calibration
    c.winding.resistance_25 = .158f;
    // measured on board number 238
    c.current_gain[0] = .975f;
    c.current_gain[1] = .975f;
    c.current_gain[2] = .986f;
    return c;
}();
