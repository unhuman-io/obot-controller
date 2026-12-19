#!/usr/bin/env python3
"""A motor_board firmware on a board of the test rack, over USB.

    test_motor_board.py motor 1-3.1       obot3_motor_enc: a motor that turns freely
    test_motor_board.py encoder 1-3.4.3   obot3_motor_9: an iC-PZ, without a motor

Uses the python module of motor-realtime. Every failure is printed, and the
motor is off at the end.
"""
import sys
import time

import motor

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


def check_timing(b):
    # 170 MHz: the fast loop has 3400 cycles, the main loop 17000
    check("fast loop, cycles at the most", b.integer("t_exec_fastloop_max") < 2400, b.text("t_exec_fastloop_max"))
    check("main loop, cycles at the most", b.integer("t_exec_mainloop_max") < 15000, b.text("t_exec_mainloop_max"))


def test_motor(b):
    started = b.wait_for_run(10)
    show_board(b)
    check("started: current zero, alignment", started is not None, started)
    if started is None:
        return
    check("no error", b.integer("error") == 0, hex(b.integer("error")))
    check("gate driver", b.integer("drv_ready") == 1 and b.integer("drv_fault") == 0)
    check("one alignment", b.integer("alignments") == 1, b.text("alignments"))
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
    if failures:
        sys.exit(f"motor board: {len(failures)} failures")
    print("motor board: ok")


if __name__ == "__main__":
    main()
