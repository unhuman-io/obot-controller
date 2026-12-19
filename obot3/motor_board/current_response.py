#!/usr/bin/env python3
"""The current controller's response on a motor, from the desired to the measured current:

    PYTHONPATH=/usr/share/motor-realtime python3 current_response.py <usb path> [i_q | i_d]

The recorder's pseudo random test signal has every frequency in it at once, and every pwm
period is recorded: the 0.16 s of one recording hold 160 periods of 1 kHz. What has nothing to
do with the test signal averages out. The motor turns slowly meanwhile.

The bandwidth here is where the current is 90 degrees late. The gain is no measure for it: with
much resistance in the motor it goes down to a plateau at some -4 dB and stays there for
several kHz, where 0.1 dB moves the frequency of a level by hundreds of Hz. The phase goes
through 90 degrees with 23 degrees per kHz, so that 0.5 degrees are 20 Hz.
"""
import sys
import time

import numpy as np

RATE = 50000.0                  # pwm periods per second
SAMPLES = 8192                  # of two channels: the recorder is full
SEGMENT = 512                   # 98 Hz from one frequency to the next
FREQUENCIES = np.fft.rfftfreq(SEGMENT, 1 / RATE)[1:]


def record(recorder, axis, repeats=2, amplitude=0.3, meanwhile=None):
    """The test signal and the measured current, with another piece of the pseudo random bits every time"""
    runs = [recorder.record(["excitation", axis], SAMPLES, meanwhile=meanwhile, test=(axis, amplitude), lead=1000 + SAMPLES * n) for n in range(repeats)]
    return [(np.array(run["excitation"]), np.array(run[axis])) for run in runs]


def response(runs):
    """At FREQUENCIES, as complex numbers"""
    window = np.hanning(SEGMENT + 1)[:-1]
    cross = power = 0
    for excitation, current in runs:
        for start in range(0, len(excitation) - SEGMENT + 1, SEGMENT // 2):
            e, i = (np.fft.rfft(window * (x[start:start + SEGMENT] - np.mean(x[start:start + SEGMENT])))[1:] for x in (excitation, current))
            cross, power = cross + np.conj(e) * i, power + abs(e) ** 2
    return cross / power


def predicted(kp, ki, resistance, inductance, delay, filter_hz):
    """The same from the motor's values and foc.cppm's controller. delay: pwm periods from a reading to
    the middle of the voltage that comes from it, and what the sensor and the driver add"""
    z = np.exp(2j * np.pi * FREQUENCIES / RATE)
    decay = np.exp(-resistance / inductance / RATE)
    x = 2 * np.pi * filter_hz / RATE
    alpha = x / (x + 1)
    loop = (kp + ki / (1 - 1 / z)) * (1 - decay) / resistance / (1 - decay / z) * z ** -delay * alpha / (1 - (1 - alpha) / z)
    return loop / (1 + loop)


def at(h, frequency):
    """dB and degrees, the mean of 15 % to both sides"""
    part = h[abs(FREQUENCIES - frequency) <= max(0.15 * frequency, FREQUENCIES[0])]
    return 20 * np.log10(np.mean(abs(part))), np.degrees(np.angle(np.mean(part / abs(part))))


def bandwidth(h):
    """Hz at which the current is 90 degrees late: a line through the phase around it"""
    use = (FREQUENCIES > 1000) & (FREQUENCIES < 12000)
    phase = np.degrees(np.unwrap(np.angle(h[use])))
    near = abs(phase + 90) < 25
    if np.count_nonzero(near) < 5:
        return float("nan")
    return float(np.polyfit(phase[near] + 90, FREQUENCIES[use][near], 1)[1])


def main():
    import motor
    from recorder import Recorder
    path, axis = sys.argv[1], (sys.argv + ["i_q"])[2]
    manager = motor.MotorManager()
    manager.get_motors_by_path([path])
    manager.set_auto_count()

    def send(mode, velocity=0):
        command = motor.Command()
        command.mode_desired = mode
        command.velocity_desired = velocity
        manager.write([command])
        manager.read()

    recorder = Recorder(lambda request: manager.motors()[0][request].get())
    try:
        end = time.time() + 0.5
        while time.time() < end:
            send(motor.ModeDesired.Velocity, 5)
            time.sleep(0.005)
        h = response(record(recorder, axis, meanwhile=lambda: send(motor.ModeDesired.Velocity, 5)))
    finally:
        send(motor.ModeDesired.Open)
    for frequency in (200, 300, 500, 1000, 2000, 3000, 4000, 6000, 8000, 10000):
        print("%6d Hz  %6.2f dB  %7.1f deg" % (frequency, *at(h, frequency)))
    print("90 degrees late at %.0f Hz" % bandwidth(h))


if __name__ == "__main__":
    main()
