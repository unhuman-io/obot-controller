#!/usr/bin/env python3
"""A motor_board firmware on a board of the test rack, over USB.

    test_motor_board.py motor 1-3.1       obot3_motor_enc: a motor that turns freely
    test_motor_board.py encoder 1-3.4.3   obot3_motor_9: an iC-PZ, without a motor

Uses the python module of motor-realtime. Every failure is printed, and the
motor is off at the end.
"""
import struct
import sys
import time

import motor

import current_response
from recorder import Recorder

OPEN, DAMPED, VELOCITY, FAULT = (int(mode) for mode in (motor.ModeDesired.Open, motor.ModeDesired.Damped, motor.ModeDesired.Velocity, motor.ModeDesired.Fault))
SEQUENCE, HOST_FAULT, FAULT_BIT = 1 << 0, 1 << 16, 1 << 31
failures = []


def check(what, good, found=""):
    print(f"{'ok' if good else 'FAILED'}: {what}: {found}")
    if not good:
        failures.append(what)


class Board:
    def __init__(self, path):
        self.manager = motor.MotorManager()
        self.manager.get_motors_by_path([path])
        self.manager.set_auto_count()
        self.motor = self.manager.motors()[0]

    def text(self, request):
        return self.motor[request].get()

    def number(self, name):
        return float(self.text(name))

    def integer(self, name):
        return int(self.text(name))

    def show(self, *names):
        print("   ", ", ".join(f"{name} {self.text(name)}" for name in names))

    def send(self, mode, velocity=None):
        self.manager.set_commands([motor.Command()])
        self.manager.set_command_mode(mode)
        if velocity is not None:
            self.manager.set_command_velocity([velocity])
        self.manager.write_saved_commands()

    def wait_for_run(self, timeout):
        start = time.time()
        while time.time() - start < timeout:
            if self.integer("phase") == 3:
                return time.time() - start
            time.sleep(0.05)
        return None


def show_board(b):
    b.show("vbus", "3v3", "Tmicro", "phase", "error", "drv_errors", "drv_ready", "drv_fault")
    b.show("fault_phase", "fault_time")
    b.show("ia", "ib", "ic", "ia_bias", "ib_bias", "ic_bias", "id", "iq")
    b.show("menc", "electrical_zero", "zero_known", "alignments", "encoder_ok")
    b.show("t_exec_fastloop", "t_exec_fastloop_max", "t_period_fastloop", "t_exec_mainloop", "t_exec_mainloop_max")


def show_driver(b):
    """What the gate driver's pins and its SPI are at, for a start that failed."""
    recorder = Recorder(b.text)
    registers = {"GPIOA MODER": 0x48000000, "GPIOA ODR": 0x48000014, "GPIOA IDR": 0x48000010, "GPIOC MODER": 0x48000800, "GPIOC ODR": 0x48000814,
                 "GPIOC IDR": 0x48000810, "SPI1 CR1": 0x40013000, "SPI1 CR2": 0x40013004, "SPI1 SR": 0x40013008}
    print("    " + ", ".join(f"{name} {int.from_bytes(recorder.read(address, 1), 'little'):#x}" for name, address in registers.items()))
    print("    drv_failed " + b.text("drv_failed") + ", settings, what was read back: " + b.text("drv_regs").replace("\n", ", "))
    for _ in range(3):
        b.show("ia", "ib", "ic", "ia_bias", "ib_bias", "ic_bias", "vbus", "drv_fault", "drv_status", "error", "fault_time")
        time.sleep(0.3)


def test_starts(path, starts=12):
    """One start after the other: the gate driver has to come up every time."""
    good = 0
    b = Board(path)
    for n in range(starts):
        try:
            b.text("reset")
        except Exception:  # it is gone before it answers
            pass
        b = None        # closes the device, for the next one to have its number
        time.sleep(1.5)
        b = Board(path)
        if b.wait_for_run(6) is not None and b.integer("error") == 0:
            good += 1
        else:
            print(f"    start {n}: phase {b.text('phase')}, error {b.integer('error'):#x}")
            show_driver(b)
    check("starts after a reset", good == starts, f"{good} of {starts}")


def check_timing(b):
    # 170 MHz: the fast loop has 3400 cycles, the main loop 17000
    check("fast loop, cycles at the most", b.integer("t_exec_fastloop_max") < 2400, b.text("t_exec_fastloop_max"))
    check("main loop, cycles at the most", b.integer("t_exec_mainloop_max") < 15000, b.text("t_exec_mainloop_max"))


def test_motor(b):
    started = b.wait_for_run(10)
    show_board(b)
    check("started: current zero, alignment", started is not None, started)
    if started is None:
        show_driver(b)
        return
    check("no error", b.integer("error") == 0, hex(b.integer("error")))
    check("gate driver", b.integer("drv_ready") == 1 and b.integer("drv_fault") == 0)
    check("the gate driver took its settings", b.integer("drv_failed") == 0, b.text("drv_regs").replace("\n", ", "))
    check("one alignment", b.integer("alignments") == 1, b.text("alignments"))
    check("no temperature for a motor without a resistance", b.integer("probes") == 0 and b.text("resistance_at=20").startswith("no probe"))
    for phase in "abc":
        check(f"i{phase} without a command, A", abs(b.number(f"i{phase}")) < 0.5, b.text(f"i{phase}"))

    for velocity in (5, -5, 50):
        b.send(motor.ModeDesired.Velocity, velocity)
        time.sleep(1)
        p0, t0 = b.number("motor_position"), time.time()
        time.sleep(2)
        p1, t1 = b.number("motor_position"), time.time()
        measured = (p1 - p0) / (t1 - t0)
        check(f"velocity {velocity} rad/s", abs(measured - velocity) < 0.1 + 0.02 * abs(velocity), measured)
        b.show("iq", "id", "vq")
        check("current at that speed, A", abs(b.number("iq")) < 0.5, b.text("iq"))

    test_recorder(b)
    test_current_response(b)

    # the electrical zero is found at the same place again
    b.send(motor.ModeDesired.Open)
    time.sleep(1)
    b.motor["cal_electrical_zero"] = b.text("electrical_zero")
    b.text("align")
    time.sleep(2.5)
    check("a second alignment", b.integer("alignments") == 2, b.text("alignments"))
    check("difference to the first, electrical degrees", abs(b.number("align_difference")) < 20, b.text("align_difference"))

    # a host that stops
    b.motor["host_timeout"] = "0.1"
    b.send(motor.ModeDesired.Velocity, 20)
    time.sleep(0.05)
    check("follows a command", b.integer("mode") == VELOCITY, b.text("mode"))
    time.sleep(0.5)
    check("brakes without commands", b.integer("mode") == DAMPED, b.text("mode"))
    check("that is no fault", b.integer("error") == SEQUENCE, hex(b.integer("error")))
    check("stands still", abs(b.number("motor_velocity")) < 5, b.text("motor_velocity"))
    for _ in range(50):
        b.send(motor.ModeDesired.Velocity, 20)
        time.sleep(0.02)
    check("goes on with the next commands", b.integer("mode") == VELOCITY and b.integer("error") == 0, b.text("mode"))
    b.motor["host_timeout"] = "0"

    # a fault
    b.send(FAULT)
    time.sleep(0.05)
    b.send(motor.ModeDesired.Velocity, 20)
    time.sleep(0.1)
    error = b.integer("error")
    check("a fault stays", error & HOST_FAULT and error & FAULT_BIT, hex(error))
    check("and keeps the motor off", b.integer("mode") == OPEN, b.text("mode"))
    check("the status says so", int(b.manager.read()[0].flags.mode) == FAULT)
    b.send(motor.ModeDesired.ClearFaults)
    time.sleep(0.05)
    b.send(motor.ModeDesired.Velocity, 20)
    time.sleep(0.5)
    check("until it is cleared", b.integer("mode") == VELOCITY and b.integer("error") == 0, hex(b.integer("error")))
    check("without another alignment", b.integer("alignments") == 2, b.text("alignments"))

    check("calibration is refused with the motor on", b.text("cal_load") == "the motor is on")
    show_board(b)
    check_timing(b)


def test_recorder(b):
    """The memory requests and the recorder, with a test signal on the motor while it turns."""
    check("the recorder took the alignment", b.integer("record_state") == 3 and b.integer("record_count") == 2730, b.text("record_count"))
    recorder = Recorder(b.text)
    raw = recorder.read(recorder.block["buffer"][0], 2730 * 6)
    current = [x[0] for x in struct.iter_unpack("<4f2I", raw)]
    begin, end = sum(current[:100]) / 100, sum(current[-100:]) / 100
    check("with its current, which comes up, A", abs(begin) < 0.1 and 0.5 < abs(end) < 0.9, (begin, end))
    check("memory that is not there", b.text("$m30000000,4") == "E14", b.text("$m30000000,4"))

    b.send(motor.ModeDesired.Velocity, 5)
    time.sleep(0.5)
    data = recorder.record(["excitation", "i_d_desired", "i_d", "v_d", "encoder"], 3000, test=("i_d", 0.2), hold=10)
    e, desired, i_d = data["excitation"], data["i_d_desired"], data["i_d"]
    levels = {round(x, 3) for x in e}
    check("the test signal", levels == {-0.2, 0.2} and all(abs(x - y) < 1e-5 for x, y in zip(e, desired)), levels)
    held = [n for n in range(1, len(e)) if e[n] != e[n - 1]]
    check("every pwm period is there", all((n - held[0]) % 10 == 0 for n in held), held[:5])
    follows = sum(x * y for x, y in zip(e[:-5], i_d[5:])) / len(e) / 0.2**2
    check("the current follows it", 0.3 < follows < 1.5, follows)
    data = recorder.record(["encoder", "i_q"], 4000, decimation=25)
    turned = (data["encoder"][-1] - data["encoder"][0]) / 2048 * 6.2832 / (3999 * 25 / 50000)
    check("velocity in a slower recording, rad/s", abs(turned - 5) < 0.3, turned)
    try:
        recorder.record([("nothing", 0x08000000, "I")], 10)
        check("the recorder takes ram only", False)
    except ValueError as e:
        check("the recorder takes ram only", True, e)
    check("no error after the recordings", b.integer("error") == 0, hex(b.integer("error")))


# The test rack's motor, from its recorded voltages and currents: ohm and H of a phase, and pwm periods
RACK_MOTOR = {"resistance": 4.23, "inductance": 0.278e-3, "delay": 1.98}


def test_current_response(b):
    """The current controllers do what their gains make of this motor: not only that they follow, but
    with the right scale, delay and filter. Other gains need no other numbers here."""
    # of the q axis. The d axis has the same ones in this motor's board_config.h
    kp, ki, filter_hz = (b.number(name) for name in ("ikp", "iki", "iq_filter"))
    expected = current_response.predicted(kp, ki, filter_hz=filter_hz, **RACK_MOTOR)
    b.send(motor.ModeDesired.Velocity, 5)
    time.sleep(0.5)
    for axis in ("i_q", "i_d"):
        # the command goes on meanwhile, for a motor whose board has a host timeout
        h = current_response.response(current_response.record(Recorder(b.text), axis, meanwhile=lambda: b.send(motor.ModeDesired.Velocity, 5)))
        for frequency in (500, 1000, 2000, 4000):
            (gain, phase), (gain_expected, phase_expected) = current_response.at(h, frequency), current_response.at(expected, frequency)
            check(f"{axis} at {frequency} Hz", abs(gain - gain_expected) < 1 and abs(phase - phase_expected) < 6,
                  f"{gain:.2f} dB {phase:.1f} deg, from the gains {gain_expected:.2f} dB {phase_expected:.1f} deg")
        measured, wanted = current_response.bandwidth(h), current_response.bandwidth(expected)
        check(f"{axis} bandwidth, 90 degrees late, Hz", abs(measured - wanted) < 300, f"{measured:.0f}, from the gains {wanted:.0f}")
    check("no error after it", b.integer("error") == 0, hex(b.integer("error")))


def test_encoder(b):
    b.wait_for_run(5)
    show_board(b)
    b.show("mraw", "merr", "mwarn", "mcrc_cnt")
    check("the encoder takes its settings", b.integer("encoder_ok") == 1)
    frames, errors = b.integer("fast_loop_count"), b.integer("mcrc_cnt")
    time.sleep(2)
    frames, errors = b.integer("fast_loop_count") - frames, b.integer("mcrc_cnt") - errors
    check("frames with a wrong checksum", errors <= frames / 10000, f"{errors} of {frames}")
    check_timing(b)


def main():
    kind, path = sys.argv[1:]
    b = Board(path)
    try:
        {"motor": test_motor, "encoder": test_encoder}[kind](b)
    finally:
        b.send(motor.ModeDesired.Open)
    if kind == "motor":
        b = None
        test_starts(path)
    if failures:
        sys.exit(f"motor board: {len(failures)} failures")
    print("motor board: ok")


if __name__ == "__main__":
    main()
