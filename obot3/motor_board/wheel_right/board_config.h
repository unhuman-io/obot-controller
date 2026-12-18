#pragma once
#include "../wheel_param.h"

// The right wheel: board motor_molex MR0, 1 mOhm shunts at a gain of 20, which
// is 0.04 A per count and +-80 A, with an iC-PZ
#define BOARD_ENCODER_ICHAUS 1
using BoardEncoder = IcHausEncoder<IcHausType::PZ, 'D', 2>;

constexpr MotorBoardConfig board_config = [] {
    MotorBoardConfig c = wheel_config("wr", .001f, drv8323::CSAGain::X20);
    c.encoder_dir = 1;
    c.phase_mode = 1;
    c.temperature_sensor = BoardTemperatureSensor::MAX31875;
    // measured on board number 105
    c.current_gain[0] = .979f;
    c.current_gain[1] = .959f;
    c.current_gain[2] = .969f;
    return c;
}();
