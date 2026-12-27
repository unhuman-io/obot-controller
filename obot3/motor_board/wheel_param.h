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
        .position = {.kp = 200, .kd = 4, .command_max = 10, .velocity_filter_frequency_hz = 400},
        .velocity = {.kp = 4, .ki = 200, .ki_limit = 9, .command_max = 10, .velocity_filter_frequency_hz = 400, .output_filter_frequency_hz = 400},
        // The motor against its tyre: 185 Hz in the air and 190 to 200 on the floor. Without this the
        // velocity loop amplifies it, 3 to 4 times on the floor, and with it 1.3 to 1.5 times
        .velocity_notch = {.frequency_hz = 190, .zero_damping = .1f, .damping = .5f},
        // rad/s^2. Out of the way: obot-rtd limits how fast the speed that it sends changes
        .acceleration_limit = 100,
    };
    c.winding = {
        .resistance_25 = .157f,         // each wheel has its own
        .num_poles = 15,
        .deadband = {.current = {.25f, .5f, .75f, 1, 1.5f, 2}, .loss = {.00068f, .00170f, .00284f, .00379f, .00523f, .00602f}},
        // 20 minutes of 10 A of d current on r1, 25 W, and 15 of cooling: one mass of 830 and
        // 940 J/K with 1.05 and 1.10 K/W fits both wheels to 1 deg C, a time constant of 15 to
        // 17 minutes. With a second, slower mass it would be up to 1.8 K/W in the end, so this
        // is more than the fit. The boards go to 69 and 80 deg C, most of it from the pwm alone
        .heat_capacity = 880,
        .thermal_resistance = 1.5f,
        // Where the wheel stands makes +-7 deg C, the noise of a probe 3: 7 positions over half an
        // electrical turn of both wheels, cold at 17 to 18 deg C. Their means are resistance_25 to 2 deg C
        .probe_error = 7,
        // 6.6 Nm and 25 W: 20 to 45 deg C above the surroundings if it stays that long
        .current_limit = 10,
    };
    c.inductance = .5e-3f;                  // on the q axis, .37e-3 on the d axis
    c.supervisor = {
        .align_current = 5,
        .align_time = 2,
        .host_timeout = .2f,        // obot-rtd sends a command every ms
    };
    return c;
}
