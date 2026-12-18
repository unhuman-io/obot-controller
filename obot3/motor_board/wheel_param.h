#pragma once
// What the two wheels have in common: the motor, and the values of
// obot_g474/param/param_obot_g474_motor_wheel*.c. A positive velocity drives
// the robot forward on both sides.
//
// Measured on r1 off the ground (sysid/), the wheels within 8 % of each other but for the friction:
//   Kt            0.66 Nm/A of peak phase current, which is 3/2 of the back emf, 0.44 V per rad/s
//   resistance    0.15 ohm a phase, with steady currents. d and q inductance 0.40 and 0.51 mH
//   deadband      a phase is short of its voltage by 0.25 V from 2 A on, 120 ns of every period: that
//                 makes the resistance look like 0.3 ohm to a small current
//   delay         39 us from a current reading to its voltage
//   inertia       0.0135 kg m^2 with the tyre, of which 0.005 is the rotor. The tyre is a
//                 spring of 4200 Nm/rad between them: a resonance at 185 Hz
//   friction      0.20 Nm left, 0.12 Nm right, and 0.003 Nm per rad/s
constexpr MotorBoardConfig wheel_config(const char* name, float shunt, drv8323::CSAGain gain) {
    MotorBoardConfig c{.name = name, .shunt = shunt};
    c.gate_driver.csa_gain = gain;
    c.current_max = 25;
    c.foc = {
        .num_poles = 15,
        // Half of the obot_g474's kp, which is 5 in 3/2 of these volts: the current sensors' noise comes out as half the voltage.
        // ki / kp is the motor's R / L: 590 Hz, 80 degrees of phase margin
        .pi_d = {.kp = 1.667f, .ki = .02667f, .ki_limit = 5.333f, .command_max = 6.667f},
        .pi_q = {.kp = 1.667f, .ki = .02667f, .ki_limit = 5.333f, .command_max = 6.667f},
        .current_filter_frequency_hz = 20000,
    };
    c.controller = {
        .position = {.kp = 200, .kd = 4, .command_max = 8, .velocity_filter_frequency_hz = 400},
        .velocity = {.kp = 4, .ki = 200, .ki_limit = 7, .command_max = 8, .velocity_filter_frequency_hz = 400, .output_filter_frequency_hz = 400},
        // The motor against its tyre: 185 Hz in the air and 190 to 200 on the floor. Without this the
        // velocity loop amplifies it, 3 to 4 times on the floor, and with it 1.3 to 1.5 times
        .velocity_notch = {.frequency_hz = 190, .zero_damping = .1f, .damping = .5f},
        // rad/s^2. Out of the way: obot-rtd limits how fast the speed that it sends changes
        .acceleration_limit = 100,
    };
    c.winding = {
        .resistance_25 = .15f,
        .num_poles = 15,
        .deadband = {.current = {.25f, .5f, .75f, 1, 1.5f, 2}, .loss = {.00068f, .00170f, .00284f, .00379f, .00523f, .00602f}},
        // With 10 A of d current on r1 for 5 minutes, 24 W, the resistance said 760 and 980 J/K.
        // The boards went to 64 and 76 deg C, with a time constant of 95 s
        .heat_capacity = 800,
        .thermal_resistance = 3,        // a guess
        // 5.3 Nm and 15 W
        .current_limit = 8,
    };
    c.supervisor = {
        .align_current = 5,
        .align_time = 2,
        .host_timeout = .2f,        // obot-rtd sends a command every ms
    };
    return c;
}
