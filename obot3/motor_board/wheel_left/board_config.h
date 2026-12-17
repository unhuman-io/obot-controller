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
    // of board number 238, until its calibration has them
    c.current_gain[0] = .975f;
    c.current_gain[1] = .975f;
    c.current_gain[2] = .986f;
    return c;
}();
