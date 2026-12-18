#pragma once
#include "../wheel_param.h"

// The right wheel's firmware for the motor_9 board of the test rack, which has
// an iC-PZ on other pins, with a PZ03S disk, and no motor
#define BOARD_ENCODER_ICHAUS 1
using BoardEncoder = IcHausEncoder<IcHausType::PZ, 'C', 13, IcHausDisk::PZ03S>;

constexpr MotorBoardConfig board_config = [] {
    MotorBoardConfig c = wheel_config("obot3_motor_9", .001f, drv8323::CSAGain::X20);
    c.has_gate_driver = false;              // its enable pin, PC13, is the encoder's chip select here
    return c;
}();
