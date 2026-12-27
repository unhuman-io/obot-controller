#!/usr/bin/env python3
"""A motor_board firmware on a board of the test rack, over USB.

    test_motor_board.py motor 1-3.1       obot3_motor_enc: a motor that turns freely
    test_motor_board.py encoder 1-3.4.3   obot3_motor_9: an iC-PZ, without a motor
    test_motor_board.py motor 1-3.1 --ubsan     the same for the firmware with the undefined behavior
                                          sanitizer (obot3_motor_enc_ubsan): what it finds is a failure

Uses the python module of motor-realtime. Every failure is printed, and the
motor is off at the end.

The test goes through all that the firmware does on a request of a host: every
variable, request and mode, the recorder, the calibration in the flash, the
faults and the starts. That is what the sanitizer's build needs: it finds
undefined behavior only in code that runs.
"""
import math
import struct
import sys
import time

import motor

import current_response
from recorder import Recorder

OPEN, DAMPED, VELOCITY, FAULT = (int(mode) for mode in (motor.ModeDesired.Open, motor.ModeDesired.Damped, motor.ModeDesired.Velocity, motor.ModeDesired.Fault))
# the other modes by their numbers in motor_messages.h
CURRENT, POSITION, TORQUE, IMPEDANCE, STATE, VOLTAGE, PHASE_LOCK, TUNING = 2, 3, 4, 5, 7, 10, 11, 18
UBSAN = "--ubsan" in sys.argv[3:]
UBSAN_CLEAN = "0 hits at 0 places"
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

    def reply(self, request):
        """The answer as the firmware wrote it, without what the transport puts behind it."""
        try:
            return self.text(request).strip("\0\n")
        except Exception as e:  # a check fails with this in it, and the test goes on
            return f"<no answer to {request}: {e}>"

    def number(self, name):
        return float(self.text(name))

    def integer(self, name):
        return int(self.text(name))

    def show(self, *names):
        print("   ", ", ".join(f"{name} {self.text(name)}" for name in names))

    def send(self, mode, velocity=None, current=None, position=None, torque=None):
        """False: this motor module can not set one of the values."""
        self.manager.set_commands([motor.Command()])
        self.manager.set_command_mode(mode)
        for name, value in (("velocity", velocity), ("current", current), ("position", position), ("torque", torque)):
            if value is None:
                continue
            setter = getattr(self.manager, "set_command_" + name, None)
            if setter is None:
                return False
            setter([value])
        self.manager.write_saved_commands()
        return True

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
        check_ubsan(b, f"before reset {n}")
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
    return b


def check_timing(b):
    # 170 MHz: the fast loop has 3400 cycles, the main loop 17000. The sanitizer's checks
    # take their share: with them the loops only have to fit
    fast, main = (3300, 16800) if UBSAN else (2400, 15000)
    check("fast loop, cycles at the most", b.integer("t_exec_fastloop_max") < fast, b.text("t_exec_fastloop_max"))
    check("main loop, cycles at the most", b.integer("t_exec_mainloop_max") < main, b.text("t_exec_mainloop_max"))


def check_ubsan(b, when):
    """Nothing found so far, in a build with the sanitizer. Its list is lost at a reset: so before every one."""
    if UBSAN:
        found = b.reply("ubsan")
        check(f"no undefined behavior {when}", found == UBSAN_CLEAN, found.replace("\n", "\n    "))


def test_ubsan(b):
    """The sanitizer is in the build that is said to have it, and what it finds gets to the host."""
    found = b.reply("ubsan")
    if not UBSAN:
        check("a build without the sanitizer", found == "off", found)
        return
    check("a build with the sanitizer", found != "off" and "hits at" in found, found)
    check_ubsan(b, "at the start")
    b.reply("ubsan_test")
    b.reply("ubsan_test")
    found = b.reply("ubsan")
    check("it finds a shift by 32 bits, twice at one place", found.startswith("2 hits at 1 places\n") and "ubsan.h:" in found and found.endswith("shift out of bounds x2"), found)
    check("and forgets it", b.reply("ubsan=0") == "ok" and b.reply("ubsan") == UBSAN_CLEAN)


def close(a, b, relative=1e-5):
    return abs(a - b) <= relative * max(abs(a), abs(b)) + 1e-30


def test_requests(b):
    """Every request of the text api, and every variable: read, written with its own value, and with what is none."""
    error = b.integer("error")
    count = b.integer("api_length")
    names = [b.reply(f"api_name={n}") for n in range(count)]
    check("the variables have names", count > 50 and all(names) and len(set(names)) == count, count)
    listed = b.reply("help").split("\n")
    check("help lists them all", listed[0] == f"{count} variables:" and listed[1:] == names, f"{len(listed) - 1} of {count}")
    for request in (f"api_name={count}", "api_name=-1", "api_name=x", "api_name=", "api_name=1x", "api_name=99999999999"):
        check(f"no name for {request}", b.reply(request) == "", b.reply(request))
    for request in ("nothing_there", "nothing=1", "kp ", "=", "=1", "KP"):
        check(f"no answer to '{request}'", b.reply(request) == "", b.reply(request))

    # Read, and set to what it is. The calibration's are for test_calibration: setting one marks it as valid
    written = 0
    for name in names:
        value = b.reply(name)
        try:
            number = float(value)
        except ValueError:
            check(f"{name} is a number", False, value)
            continue
        if name.startswith("cal_"):
            continue
        answer = b.reply(f"{name}={value}")
        if answer == f"{name} set {value}":
            written += 1
            after = float(b.reply(name))
            # one that is measured may have moved on
            check(f"{name} is what it was set to", close(after, number, 1e-4) or (math.isnan(number) and math.isnan(after)), f"{value} -> {after}")
        else:
            check(f"{name} can not be written", answer == f"{name} error", answer)
    check("variables that can be written", written >= 25, written)
    # what is no number, or none that fits, is refused and changes nothing
    kp, timeout = b.reply("ikp"), b.reply("host_timeout")
    for value in ("", "abc", "1.5x", "1e39", "-1e39", "nan", "inf", "1 2", "0x10", "--1"):
        check(f"ikp={value} is refused", b.reply(f"ikp={value}") == "ikp error", b.reply("ikp"))
    check("and ikp is what it was", b.reply("ikp") == kp, b.reply("ikp"))
    for value in ("", "abc", "1.5", "99999999999999999999", "1 "):
        check(f"cal_valid={value} is refused", b.reply(f"cal_valid={value}") == "cal_valid error")
    for name in ("phase", "vbus", "fast_loop_count", "Tmicro"):
        check(f"{name} can not be written", b.reply(f"{name}=1") == f"{name} error")
    check("a float with an exponent", b.reply("host_timeout=2.5e-1") == "host_timeout set 2.5e-1" and close(b.number("host_timeout"), 0.25))
    b.reply(f"host_timeout={timeout}")

    # the board
    check("name", b.reply("name") in ("obot3_motor_enc", "obot3_motor_9", "wl", "wr") and b.reply("config") == b.reply("name"), b.reply("name"))
    check("serial number", len(b.reply("serial")) == 12 and int(b.reply("serial"), 16) >= 0, b.reply("serial"))
    check("versions", len(b.reply("version")) >= 7 and b.reply("messages_version")[0].isdigit(), (b.reply("version"), b.reply("messages_version")))
    registers = b.reply("drv_regs").split("\n")
    check("the gate driver's registers", len(registers) == 6 and all(len(line.split()) == 3 for line in registers[:5]) and registers[5].endswith("A"), registers)
    check("a temperature of the processor", 5 < b.number("Tmicro") < 90 and 3.1 < b.number("3v3") < 3.5, (b.text("Tmicro"), b.text("3v3")))

    # the gdb packets: memory, the ones that only answer, a monitor command, and what is none
    recorder = Recorder(b.text)
    config, words = recorder.block["config"]
    saved = recorder.read(config, words)
    check("memory, read in pieces", len(saved) == 4 * words and recorder.read(config + 4, 1) == saved[4:8])
    recorder.write(config, bytes(range(16)))
    check("memory, written", recorder.read(config, 4) == bytes(range(16)))
    recorder.write(config, saved)
    check("and back", recorder.read(config, words) == saved)
    check("an odd address and length", b.reply("$m%x,3" % (config + 1)) == saved[1:4].hex(), b.reply("$m%x,3" % (config + 1)))
    check("more than a reply holds", len(b.reply("$m%x,400" % recorder.block["buffer"][0])) == 512)
    for packet in ("$m30000000,4", "$m30000002,1", "$M30000000,1:00", "$M30000000,4:00000000"):
        check(f"no memory for {packet}", b.reply(packet) == "E14", b.reply(packet))
    check("a write with other bytes than it says", b.reply("$M%x,4:0000" % config) == "E01")
    for packet, answer in (("$g", "0" * 136), ("$c", "OK"), ("$b", "OK"), ("$y", "continued"), ("$qRcmd," + b"name".hex(), (b.reply("name") + "\n").encode().hex()),
                           ("$qRcmd," + b"ikp".hex(), (kp + "\n").encode().hex())):
        check(f"gdb packet {packet}", b.reply(packet) == answer, b.reply(packet))
    for packet in ("$", "$m", "$m,", "$m20000000", "$M20000000,4", "$qSupported", "$Z0,0,0", "$?", "$qRcmd"):
        check(f"no answer to {packet}", b.reply(packet) == "", b.reply(packet))

    # the recorder's requests, with settings that do not work
    check("the recorder's signals", len(recorder.signals) >= 15 and set(recorder.block) == {"config", "buffer", "test_signal"}, sorted(recorder.signals))
    b.reply("record=0")
    for channels, decimation, samples in ((0, 1, 10), (9, 1, 10), (1, 0, 10), (1, 1, 0), (2, 1, 8193), (1, 1, 0xFFFFFFFF)):
        recorder.write(config, struct.pack("<6I", channels, decimation, samples, 0, 0, recorder.signals["i_a"][0]) + struct.pack("<I", recorder.signals["i_b"][0]))
        check(f"no recording of {channels} channels, every {decimation}., {samples} samples", b.reply("record") == "these settings do not work", b.reply("record"))
    for address in (0, 0x20000001, 0x08002000, 0x40000000, 0xE0001004, 0x20018000):
        recorder.write(config, struct.pack("<6I", 1, 1, 10, 0, 0, address))
        check(f"no recording of {address:#x}", b.reply("record") == "these settings do not work", b.reply("record"))
    check("recorder off", b.reply("record=0") == "ok" and b.integer("record_state") == 0)
    recorder.write(config, saved)
    check("no other error after the requests", b.integer("error") == error, hex(b.integer("error")))


def test_calibration(b):
    """The calibration in the flash, with the motor off: saved, loaded, kept over a reset by test_starts, erased."""
    check("the motor is off", b.integer("mode") == OPEN, b.text("mode"))
    answer = b.reply("cal_erase")
    check("erase", answer == "ok", answer)
    check("nothing stored after it", b.integer("cal_sequence") == 0 and b.reply("cal_load") == "no calibration" and b.integer("cal_valid") == 0, b.text("cal_sequence"))
    check("take what is in use", b.reply("cal_take") == "ok")
    valid = b.integer("cal_valid")
    check("the current sensors' zeros are in it", valid & 4 and all(abs(b.number(f"cal_i{phase}_bias") - b.number(f"i{phase}_bias")) < 0.2 for phase in "abc"), valid)
    b.reply("cal_position_zero=1234")
    check("setting one marks it", b.integer("cal_valid") == valid | 2 and b.integer("cal_position_zero") == 1234, b.text("cal_valid"))
    check("save", b.reply("cal_save") == "ok" and b.integer("cal_sequence") == 1, b.text("cal_sequence"))
    check("the same again is no new record", b.reply("cal_save") == "ok" and b.integer("cal_sequence") == 1, b.text("cal_sequence"))
    b.reply("cal_position_zero=-77")
    b.reply("cal_resistance=1.25")
    check("another one is, on the other page", b.reply("cal_save") == "ok" and b.integer("cal_sequence") == 2, b.text("cal_sequence"))
    b.reply("cal_position_zero=5")
    b.reply("cal_valid=0")
    position = b.number("motor_position")
    check("load brings it back", b.reply("cal_load") == "ok" and b.integer("cal_position_zero") == -77 and b.integer("cal_valid") == valid | 2 | 8 and close(b.number("cal_resistance"), 1.25),
          (b.text("cal_position_zero"), b.text("cal_valid")))
    time.sleep(0.05)
    counts = 2048 if b.reply("name") == "obot3_motor_enc" else 1 << 24
    moved = b.number("motor_position") - position
    check("and into use: the position's zero", abs(abs(moved) - 77 * 2 * math.pi / counts) < 0.02, moved)
    check("no error from it", b.integer("error") == 0, hex(b.integer("error")))


def test_calibration_kept(b):
    """After a reset: what was saved is in use, and then it is erased for the next test."""
    check("the calibration is there after a reset", b.integer("cal_sequence") == 2 and b.integer("cal_position_zero") == -77, (b.text("cal_sequence"), b.text("cal_position_zero")))
    check("erase", b.reply("cal_erase") == "ok" and b.integer("cal_sequence") == 0 and b.integer("cal_valid") == 0, b.text("cal_sequence"))
    check_ubsan(b, "after the calibration")


def test_modes(b):
    """The modes that the velocity tests do not use, each for a moment, and commands that are none."""
    def run(what, mode, expected, seconds=0.3, **values):
        if not b.send(mode, **values):
            print(f"    skipped: {what}, this motor module does not set {list(values)}")
            return False
        time.sleep(seconds)
        check(f"{what}: mode", b.integer("mode") == expected and b.integer("error") == 0, (b.text("mode"), hex(b.integer("error"))))
        return True

    def velocity(seconds=0.3):
        # motor_velocity is that of one pwm period, which is no or one count: from the position
        p0, t0 = b.number("motor_position"), time.time()
        time.sleep(seconds)
        return (b.number("motor_position") - p0) / (time.time() - t0)

    b.send(motor.ModeDesired.Open)
    time.sleep(0.5)
    # A free motor is at the voltage limit soon, and there the current is gone: looked at right away, and at what
    # it has done to the motor
    if b.send(CURRENT, current=0.15):
        first = [(b.number("iq"), b.number("vq")) for _ in range(5)]
        time.sleep(0.1)
        print("    iq, vq:", ", ".join(f"{iq:.3f} {vq:.2f}" for iq, vq in first), "and then", b.text("iq"), b.text("vq"))
        check("current: mode", b.integer("mode") == CURRENT and b.integer("error") == 0, (b.text("mode"), hex(b.integer("error"))))
        speed = velocity(0.1)
        check("current: the current, or the speed that it gave, rad/s", max(abs(iq - 0.15) for iq, _ in first) < 0.1 or speed > 50, speed)
    else:
        print("    skipped: current, this motor module does not set it")
    run("damped", DAMPED, DAMPED, 1)
    slow = velocity()
    check("damped: slows down, rad/s", abs(slow) < 20, slow)
    # the voltage is where the current is in the command. 0.5 V on 4 ohm
    if run("voltage", VOLTAGE, VOLTAGE, 0.3, current=0.5):
        check("voltage: the voltage", abs(b.number("vq") - 0.5) < 0.05 and abs(b.number("iq")) < 0.5, (b.text("vq"), b.text("iq")))
    run("damped again", DAMPED, DAMPED, 1)
    if run("phase lock", PHASE_LOCK, PHASE_LOCK, 0.4, current=0.4):
        check("phase lock: the current is on the d axis", abs(b.number("id") - 0.4) < 0.15 and abs(b.number("iq")) < 0.2, (b.text("id"), b.text("iq")))
    b.send(motor.ModeDesired.Open)
    time.sleep(0.3)
    position = b.number("motor_position")
    if run("position", POSITION, POSITION, 0.5, position=position):
        check("position: stays where it is", abs(b.number("motor_position") - position) < 0.2, b.number("motor_position") - position)
        run("position: a step", POSITION, POSITION, 1, position=position + 1)
        check("position: goes there", abs(b.number("motor_position") - position - 1) < 0.4, b.number("motor_position") - position)
    # without a torque sensor and without gains for it these give no current, and run all the same
    if run("torque", TORQUE, TORQUE, 0.2, torque=0.0):
        check("torque: no current", abs(b.number("iq")) < 0.2, b.text("iq"))
    run("impedance", IMPEDANCE, IMPEDANCE, 0.2)
    run("velocity again", VELOCITY, VELOCITY, 0.5, velocity=5.0)
    # modes that this firmware does not have are open
    for mode in (STATE, TUNING, 100, 247):
        run(f"mode {mode} is open", mode, OPEN, 0.1)
    # A command with a value that is no number, or far too large, is dropped: the one before it stays
    run("velocity", VELOCITY, VELOCITY, 0.5, velocity=5.0)
    dropped = b.integer("invalid_command_count")
    for value in (float("nan"), float("inf"), -float("inf"), 1e30, -3e38):
        b.send(motor.ModeDesired.Velocity, velocity=value)
        time.sleep(0.05)
    time.sleep(0.5)
    check("commands that are no numbers are dropped", b.integer("invalid_command_count") - dropped >= 5 * 400, b.integer("invalid_command_count") - dropped)
    after = velocity(0.5)
    check("and the motor goes on as before", b.integer("mode") == VELOCITY and abs(after - 5) < 1.5 and b.integer("error") == 0, (b.text("mode"), hex(b.integer("error")), after))
    b.send(motor.ModeDesired.Open)
    time.sleep(0.3)
    check_ubsan(b, "after the modes")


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
    passes, begin = b.integer("main_loop_count"), time.time()
    test_ubsan(b)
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
    test_modes(b)
    test_requests(b)
    test_calibration(b)
    show_board(b)
    check_timing(b)
    check_ubsan(b, "in the whole test")
    passes = b.integer("main_loop_count") - passes
    check("no reset in between", passes > 9000 * (time.time() - begin), passes)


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
    passes, begin = b.integer("main_loop_count"), time.time()
    test_ubsan(b)
    test_requests(b)
    check_timing(b)
    check_ubsan(b, "in the whole test")
    passes = b.integer("main_loop_count") - passes
    check("no reset in between", passes > 9000 * (time.time() - begin), passes)


def main():
    kind, path = sys.argv[1:3]
    b = Board(path)
    try:
        {"motor": test_motor, "encoder": test_encoder}[kind](b)
    finally:
        b.send(motor.ModeDesired.Open)
    if kind == "motor":
        b = None
        b = test_starts(path, 4 if UBSAN else 12)
        test_calibration_kept(b)
        b.send(motor.ModeDesired.Open)
    if failures:
        sys.exit(f"motor board: {len(failures)} failures")
    print("motor board: ok")


if __name__ == "__main__":
    main()
