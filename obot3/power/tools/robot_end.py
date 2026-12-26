#!/usr/bin/env python3
"""The robot's end of the e-stop remote's radio link, on a Linux computer with
Bluetooth LE: for trying a remote (or the bench card, power_remote_evb) before
there is a power board.

It does over the air what the power board's radio processor does (../README.md,
"Over the air"; ../common/messages.cppm): it says a status frame ten times a
second and listens for the remote's heartbeat, both as manufacturer data of
advertisements, each ending in a CMAC with the pairing key. What it makes of
the heartbeat is a small part of what the board does (ControllerLogic), by the
same rules: the red button out gives PAUSE, a press of PAUSE toggles PAUSE and
RUN, the red button in or no remote gives STOP. It is always "on": PAUSE held
(the power request) is shown and nothing more. A line is printed when
something changes.

    sudo ./robot_end.py                    a new key; prints the line to type at the remote's console
    sudo ./robot_end.py --key <32 hex>     the key of an earlier run
    ./robot_end.py --self-test             the frames and the CMAC against known values, no radio

Nothing but Python 3.6 or newer is needed. It talks to the Bluetooth adapter
with HCI commands on a raw socket (root), next to whatever else uses the
adapter, and switches its own scanning and advertising off again at the end.
"""
import argparse
import ctypes
import os
import select
import signal
import socket
import struct
import sys
import time

# ---- AES-128 (encryption only) and CMAC, as ../common/aes.cppm ---------------------------------------


def _make_box():
    box = [0] * 256
    p = q = 1
    while True:
        p = (p ^ (p << 1) ^ (0x1B if p & 0x80 else 0)) & 0xFF       # p times 3
        q ^= q << 1                                                 # q divided by 3
        q ^= q << 2
        q ^= q << 4
        q &= 0xFF
        if q & 0x80:
            q ^= 0x09
        turned = lambda n: ((q << n) | (q >> (8 - n))) & 0xFF
        box[p] = q ^ turned(1) ^ turned(2) ^ turned(3) ^ turned(4) ^ 0x63
        if p == 1:
            break
    box[0] = 0x63
    return box


_BOX = _make_box()


def _double(x):
    return ((x << 1) ^ (0x1B if x & 0x80 else 0)) & 0xFF


class Aes128:
    def __init__(self, key):
        assert len(key) == 16
        words = [list(key[4 * k:4 * k + 4]) for k in range(4)]
        constant = 1
        for k in range(4, 44):
            word = list(words[k - 1])
            if k % 4 == 0:
                word = [_BOX[word[1]] ^ constant, _BOX[word[2]], _BOX[word[3]], _BOX[word[0]]]
                constant = _double(constant)
            words.append([a ^ b for a, b in zip(word, words[k - 4])])
        self.round_keys = [sum(words[4 * r:4 * r + 4], []) for r in range(11)]

    def encrypt(self, block):
        s = [a ^ b for a, b in zip(block, self.round_keys[0])]
        for r in range(1, 11):
            s = [_BOX[x] for x in s]
            s = [s[(k + 4 * (k % 4)) % 16] for k in range(16)]      # the rows shifted (the state is column by column)
            if r < 10:
                mixed = []
                for c in range(4):
                    a = s[4 * c:4 * c + 4]
                    every = a[0] ^ a[1] ^ a[2] ^ a[3]
                    mixed += [a[k] ^ every ^ _double(a[k] ^ a[(k + 1) % 4]) for k in range(4)]
                s = mixed
            s = [a ^ b for a, b in zip(s, self.round_keys[r])]
        return bytes(s)


def aes_cmac(key, message):
    """RFC 4493; key: an Aes128"""
    def shifted(block):
        number = int.from_bytes(block, "big") << 1
        if number >> 128:
            number ^= 0x87
        return (number & ((1 << 128) - 1)).to_bytes(16, "big")
    k1 = shifted(key.encrypt(bytes(16)))
    k2 = shifted(k1)
    blocks = max(1, (len(message) + 15) // 16)
    whole = len(message) == 16 * blocks
    last = message[16 * (blocks - 1):]
    if whole:
        last = bytes(a ^ b for a, b in zip(last, k1))
    else:
        last = bytes(a ^ b for a, b in zip(last + b"\x80" + bytes(15 - len(last)), k2))
    x = bytes(16)
    for k in range(blocks - 1):
        x = key.encrypt(bytes(a ^ b for a, b in zip(x, message[16 * k:16 * k + 16])))
    return key.encrypt(bytes(a ^ b for a, b in zip(x, last)))


# ---- the frames, as ../common/messages.cppm --------------------------------------------------------
STATES = ["OFF", "START", "STOP", "PAUSE", "RUN", "HALT", "CHARGE", "FAULT"]
OFF, STARTING, STOPPED, PAUSED, RUNNING, SHUTTING_DOWN, CHARGING, FAULT = range(8)
STOP_RUN, STOP_STOP, STOP_BROKEN = range(3)
FAULT_STOP_WIRING = 1 << 7
HEARTBEAT_SIZE = 4 + 5 + 8
STATUS_FRAME_SIZE = 4 + 10 + 4
COMPANY = 0xFFFF            # "manufacturer data" of nobody: the Bluetooth number for tests and in-house use


def radio_code(key, kind, session, frame, size):
    return aes_cmac(key, kind + struct.pack("<I", session) + frame)[:size]


def make_status_frame(key, session, state, faults=0, bus_on=False, computer_on=True, remote_linked=False, remote_docked=False,
                      battery_cv=0, battery_ca=0, bus_cv=0, battery_percent=255):
    flags = (1 if bus_on else 0) | (2 if computer_on else 0) | (4 if remote_linked else 0) | (8 if remote_docked else 0)
    frame = struct.pack("<IBBBHhHB", session, state, faults, flags, battery_cv, battery_ca, bus_cv, battery_percent)
    return frame + radio_code(key, b"S", session, frame, 4)


def take_heartbeat(key, session, last_counter, frame):
    """The remote's status as a dict and its counter, or None: not from the remote that has
    our key, not for this session, or not newer than last_counter."""
    if len(frame) != HEARTBEAT_SIZE or radio_code(key, b"H", session, frame[:9], 8) != frame[9:]:
        return None
    counter, stop, presses, flags, cell_mv = struct.unpack("<IBBBH", frame[:9])
    if counter <= last_counter:
        return None
    return {"counter": counter, "stop": stop if stop in (STOP_RUN, STOP_STOP) else STOP_BROKEN, "pause_presses": presses,
            "docked": bool(flags & 1), "charging": bool(flags & 2), "power_request": bool(flags & 4), "cell_level": flags >> 4,
            "cell_mv": cell_mv}


def unpack_status(frame):
    """session, state, faults, flags, battery V / 100, battery A / 100, bus V / 100, per cent"""
    return struct.unpack("<IBBBHhHB", frame[:14])


def make_heartbeat(key, session, counter, stop, presses, flags, cell_mv):
    frame = struct.pack("<IBBBH", counter, stop, presses, flags, cell_mv)
    return frame + radio_code(key, b"H", session, frame, 8)


def self_test():
    # RFC 4493's examples
    key = Aes128(bytes.fromhex("2b7e151628aed2a6abf7158809cf4f3c"))
    message = bytes.fromhex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
                            "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710")
    for length, mac in ((0, "bb1d6929e95937287fa37d129b756746"), (16, "070a16b46b4d4144f79bdd9dd04a287c"),
                        (40, "dfa66747de9ae63030ca32611497c827"), (64, "51f0bebf7e3b9d92fc49741779363cfe")):
        assert aes_cmac(key, message[:length]).hex() == mac, length
    assert Aes128(bytes(range(16))).encrypt(bytes.fromhex("00112233445566778899aabbccddeeff")).hex() == "69c4e0d86a7b0430d8cdb78070b4c55a"
    # the same two frames as ../test/test_power.cpp (test_messages): this file and the firmware agree on every byte
    status = make_status_frame(key, 0x12345678, RUNNING, faults=0x10, bus_on=True, computer_on=True, remote_linked=True,
                               battery_cv=3895, battery_ca=-314, bus_cv=3880, battery_percent=70)
    assert status.hex() == GOLDEN_STATUS, status.hex()
    heartbeat = make_heartbeat(key, 0x12345678, 7, STOP_RUN, 3, 4 << 4 | 4, 3900)
    assert heartbeat.hex() == GOLDEN_HEARTBEAT, heartbeat.hex()
    taken = take_heartbeat(key, 0x12345678, 6, heartbeat)
    assert taken == {"counter": 7, "stop": STOP_RUN, "pause_presses": 3, "docked": False, "charging": False, "power_request": True,
                     "cell_level": 4, "cell_mv": 3900}, taken
    assert take_heartbeat(key, 0x12345678, 7, heartbeat) is None            # not newer
    assert take_heartbeat(key, 0x12345679, 6, heartbeat) is None            # another session
    assert take_heartbeat(Aes128(bytes(16)), 0x12345678, 6, heartbeat) is None
    assert take_heartbeat(key, 0x12345678, 6, heartbeat[:-1]) is None
    # an advertisement and back
    assert manufacturer_data(advertisement(heartbeat)) == heartbeat
    assert manufacturer_data(bytes.fromhex("0201060303aafe")) is None
    assert manufacturer_data(bytes.fromhex("05ff4c001234")) is None         # somebody else's
    assert manufacturer_data(bytes.fromhex("02010609ff")) is None           # cut short

    # the robot's end with a remote that is played here: it starts, lets the button out, presses PAUSE
    # twice, pushes the button in and lets it out, has a wire come off, and goes silent
    robot = Robot(key, 0.0)
    count = [0]

    def remote_says(now, stop=STOP_RUN, presses=0):
        count[0] += 1
        took = robot.heard(make_heartbeat(key, robot.session, count[0], stop, presses, 4 << 4, 3900), -50, now)
        robot.update(now)
        return took
    robot.update(0.0)
    assert robot.state == STOPPED and not robot.fresh(0.0)
    first = robot.session
    assert unpack_status(robot.status_frame(0.0, 3800)) == (first, STOPPED, 0, 2, 3800, 0, 0, 255)
    assert remote_says(0.10, STOP_STOP) and robot.state == STOPPED
    assert remote_says(0.12) and robot.state == PAUSED                      # button out: powered, not moving
    assert unpack_status(robot.status_frame(0.12, 3800)) == (first, PAUSED, 0, 1 | 2 | 4, 3800, 0, 3800, 255)
    assert remote_says(0.14, presses=1) and robot.state == RUNNING
    assert remote_says(0.16, presses=1) and robot.state == RUNNING
    assert remote_says(0.18, presses=2) and robot.state == PAUSED
    assert remote_says(0.20, presses=3) and robot.state == RUNNING
    assert remote_says(0.22, STOP_STOP, 3) and robot.state == STOPPED
    assert remote_says(0.24, presses=3) and robot.state == PAUSED           # out again: not RUN by itself
    assert remote_says(0.26, STOP_BROKEN, 3) and robot.state == STOPPED and robot.faults == FAULT_STOP_WIRING
    assert remote_says(0.28, presses=3) and robot.state == PAUSED and robot.faults == 0
    assert remote_says(0.30, presses=4) and robot.state == RUNNING
    replay = make_heartbeat(key, robot.session, count[0], STOP_RUN, 4, 4 << 4, 3900)
    assert not robot.heard(replay, -50, 0.31)                               # the same frame again
    robot.update(0.30 + HEARTBEAT_TIMEOUT_S + 0.01)
    assert robot.state == STOPPED and robot.session == first                # silent: stopped at once
    robot.update(1.40)
    assert robot.session != first and robot.last_counter == 0               # silent for a second: a new session
    assert not robot.heard(replay, -50, 1.41)                               # what was recorded is worth nothing now
    count[0] = 0
    assert remote_says(1.50, presses=9) and robot.state == PAUSED           # the remote again, counting from 1:
    assert remote_says(1.52, presses=9) and robot.state == PAUSED           # presses while it was not heard do not count
    line, shown = robot.line(1.52)
    assert line == "remote: button OUT, pause presses 9, cell 3900 mV (level 4), -50 dBm  ->  robot PAUSE", line
    # a new session every few seconds: the one before is good until the remote is heard with the new one
    second = robot.session
    now = 1.52
    while now < 1.40 + SESSION_PERIOD_S - 0.05:                             # (the session began at 1.40)
        now += 0.02
        assert remote_says(now, presses=9) and robot.session == second
    now = 1.40 + SESSION_PERIOD_S
    held = make_heartbeat(key, second, count[0] + 1, STOP_RUN, 9, 4 << 4, 3900)     # one that somebody keeps for later
    now += 0.02
    assert remote_says(now, presses=9) and robot.session != second and robot.previous == second
    third, old_count = robot.session, count[0]
    assert robot.heard(make_heartbeat(key, second, old_count + 2, STOP_RUN, 9, 4 << 4, 3900), -50, now + 0.02)  # not heard of it yet
    count[0] = 0
    assert remote_says(now + 0.04, presses=9) and robot.session == third and robot.previous == 0 and robot.state == PAUSED
    assert not robot.heard(held, -50, now + 0.06)                           # the old session is over
    print("self-test passed")


GOLDEN_STATUS = "78563412041007370fc6fe280f46bee8e003"
GOLDEN_HEARTBEAT = "070000000003443c0f6cb6d5b32bf6254c"


# ---- advertisements ---------------------------------------------------------------------------------
def advertisement(frame):
    return bytes([2, 0x01, 0x06, len(frame) + 3, 0xFF, COMPANY & 0xFF, COMPANY >> 8]) + frame


def manufacturer_data(data):
    """Our frame out of an advertisement's parts (length, kind, content), or None"""
    at = 0
    while at + 1 < len(data) and data[at] != 0:
        length, kind = data[at], data[at + 1]
        if at + 1 + length > len(data):
            return None
        if kind == 0xFF and length >= 3 and data[at + 2] | data[at + 3] << 8 == COMPANY:
            return bytes(data[at + 4:at + 1 + length])
        at += 1 + length
    return None


# ---- the Bluetooth adapter, by HCI commands ---------------------------------------------------------------
AF_BLUETOOTH, BTPROTO_HCI, SOL_HCI, HCI_FILTER = 31, 1, 0, 2
EVENT_COMMAND_COMPLETE, EVENT_COMMAND_STATUS, EVENT_LE_META = 0x0E, 0x0F, 0x3E
LE_ADVERTISING_REPORT, LE_EXTENDED_ADVERTISING_REPORT = 0x02, 0x0D
READ_BD_ADDR = 0x1009
LE_SET_ADVERTISING_PARAMETERS, LE_SET_ADVERTISING_DATA, LE_SET_ADVERTISE_ENABLE = 0x2006, 0x2008, 0x200A
LE_SET_SCAN_PARAMETERS, LE_SET_SCAN_ENABLE = 0x200B, 0x200C
LE_SET_EXT_ADV_PARAMETERS, LE_SET_EXT_ADV_DATA, LE_SET_EXT_ADV_ENABLE, LE_REMOVE_ADV_SET = 0x2036, 0x2037, 0x2039, 0x203C
LE_SET_EXT_SCAN_PARAMETERS, LE_SET_EXT_SCAN_ENABLE = 0x2041, 0x2042
COMMAND_DISALLOWED = 0x0C
ADV_SET = 1                 # our advertising set, where the adapter has sets (0 is what the system would use first)


class HciError(Exception):
    pass


class Adapter:
    def __init__(self, index):
        self.sock = socket.socket(AF_BLUETOOTH, socket.SOCK_RAW, BTPROTO_HCI)
        # (Python is not always built with Bluetooth addresses: bind by the C library)
        libc = ctypes.CDLL(None, use_errno=True)
        address = struct.pack("<HHH", AF_BLUETOOTH, index, 0)
        if libc.bind(self.sock.fileno(), address, len(address)) != 0:
            raise OSError(ctypes.get_errno(), "hci%d: %s" % (index, os.strerror(ctypes.get_errno())))
        # events only: command complete, command status, LE
        events = 1 << EVENT_COMMAND_COMPLETE | 1 << EVENT_COMMAND_STATUS | 1 << EVENT_LE_META
        # (struct hci_ufilter: 14 bytes of content, 16 with the padding at its end, and newer kernels want all 16)
        self.sock.setsockopt(SOL_HCI, HCI_FILTER, struct.pack("<IIIHxx", 1 << 4, events & 0xFFFFFFFF, events >> 32, 0))
        self.pending = []           # advertisements that came while a command's answer was waited for
        self.extended = False       # the adapter wants the newer commands (somebody has used them since its reset)

    def close(self):
        self.sock.close()

    def command(self, opcode, parameters=b"", timeout=2.0):
        """Sends a command, waits for its answer: (status, the rest of the return parameters)"""
        self.sock.send(struct.pack("<BHB", 0x01, opcode, len(parameters)) + parameters)
        end = time.monotonic() + timeout
        while True:
            left = end - time.monotonic()
            if left <= 0 or not select.select([self.sock], [], [], left)[0]:
                raise HciError("no answer to command %#06x" % opcode)
            packet = self.sock.recv(260)
            if len(packet) < 3 or packet[0] != 0x04:
                continue
            if packet[1] == EVENT_COMMAND_COMPLETE and len(packet) >= 7 and struct.unpack_from("<H", packet, 4)[0] == opcode:
                return packet[6], packet[7:]
            if packet[1] == EVENT_COMMAND_STATUS and len(packet) >= 7 and struct.unpack_from("<H", packet, 5)[0] == opcode:
                return packet[3], b""
            if packet[1] == EVENT_LE_META:
                self.pending.append(packet)

    def must(self, opcode, parameters=b""):
        status, rest = self.command(opcode, parameters)
        if status != 0:
            raise HciError("command %#06x: status %#04x" % (opcode, status))
        return rest

    def address(self):
        return self.must(READ_BD_ADDR)[:6]          # least significant byte first, as it goes over the air

    # -- advertising: not connectable, not scannable, our public address, all three channels
    def advertise(self, data, interval_ms):
        units = max(0x20, min(0x4000, interval_ms * 8 // 5))
        if not self.extended:
            status, _ = self.command(LE_SET_ADVERTISE_ENABLE, b"\x00")
            if status == COMMAND_DISALLOWED:
                self.extended = True
        if self.extended:
            self.command(LE_SET_EXT_ADV_ENABLE, bytes([0, 1, ADV_SET, 0, 0, 0]))
            interval = struct.pack("<I", units)[:3]
            # legacy PDUs, neither connectable nor scannable (0x0010); 1M PHY
            self.must(LE_SET_EXT_ADV_PARAMETERS, bytes([ADV_SET]) + struct.pack("<H", 0x0010) + interval + interval +
                      bytes([7, 0, 0]) + bytes(6) + bytes([0, 0x7F, 1, 0, 1, 0, 0]))
        else:
            self.must(LE_SET_ADVERTISING_PARAMETERS, struct.pack("<HHBBB", units, units, 3, 0, 0) + bytes(6) + bytes([7, 0]))
        self.advertising_data(data)
        if self.extended:
            self.must(LE_SET_EXT_ADV_ENABLE, bytes([1, 1, ADV_SET, 0, 0, 0]))
        else:
            self.must(LE_SET_ADVERTISE_ENABLE, b"\x01")

    def advertising_data(self, data):
        assert len(data) <= 31
        if self.extended:
            self.must(LE_SET_EXT_ADV_DATA, bytes([ADV_SET, 3, 1, len(data)]) + data)
        else:
            self.must(LE_SET_ADVERTISING_DATA, bytes([len(data)]) + data + bytes(31 - len(data)))

    # -- scanning: passive, all the time, every packet (repeats too: each heartbeat is news)
    def scan(self, interval_ms=60):
        units = interval_ms * 8 // 5
        if not self.extended:
            status, _ = self.command(LE_SET_SCAN_ENABLE, b"\x00\x00")
            if status == COMMAND_DISALLOWED:
                self.extended = True
        if self.extended:
            self.command(LE_SET_EXT_SCAN_ENABLE, bytes(6))
            self.must(LE_SET_EXT_SCAN_PARAMETERS, bytes([0, 0, 1, 0]) + struct.pack("<HH", units, units))
            self.must(LE_SET_EXT_SCAN_ENABLE, bytes([1, 0, 0, 0, 0, 0]))
        else:
            self.must(LE_SET_SCAN_PARAMETERS, struct.pack("<BHHBB", 0, units, units, 0, 0))
            self.must(LE_SET_SCAN_ENABLE, b"\x01\x00")

    def stop(self):
        for opcode, parameters in ((LE_SET_EXT_SCAN_ENABLE, bytes(6)), (LE_SET_EXT_ADV_ENABLE, bytes([0, 1, ADV_SET, 0, 0, 0])),
                                   (LE_REMOVE_ADV_SET, bytes([ADV_SET]))) if self.extended else (
                                       (LE_SET_SCAN_ENABLE, b"\x00\x00"), (LE_SET_ADVERTISE_ENABLE, b"\x00")):
            try:
                self.command(opcode, parameters)
            except (HciError, OSError):
                pass

    def reports(self, timeout):
        """Advertisements heard: (address, data, rssi) each; waits up to `timeout` s for the first"""
        packets, self.pending = self.pending, []
        if not packets and select.select([self.sock], [], [], timeout)[0]:
            packets.append(self.sock.recv(260))
        while select.select([self.sock], [], [], 0)[0]:
            packets.append(self.sock.recv(260))
        found = []
        for packet in packets:
            if len(packet) < 5 or packet[0] != 0x04 or packet[1] != EVENT_LE_META:
                continue
            kind, count, at = packet[3], packet[4], 5
            for _ in range(count):
                if kind == LE_ADVERTISING_REPORT:           # kind, address type, address, data length, data, rssi
                    if at + 9 > len(packet) or at + 9 + packet[at + 8] + 1 > len(packet):
                        break
                    length = packet[at + 8]
                    found.append((packet[at + 2:at + 8], packet[at + 9:at + 9 + length], struct.unpack_from("b", packet, at + 9 + length)[0]))
                    at += 9 + length + 1
                elif kind == LE_EXTENDED_ADVERTISING_REPORT:
                    # kind (2), address type, address (6), phys (2), set, tx power, rssi, periodic interval (2),
                    # direct address type, direct address (6), data length, data
                    if at + 24 > len(packet) or at + 24 + packet[at + 23] > len(packet):
                        break
                    length = packet[at + 23]
                    found.append((packet[at + 3:at + 9], packet[at + 24:at + 24 + length], struct.unpack_from("b", packet, at + 13)[0]))
                    at += 24 + length
                else:
                    break
        return found


def address_text(address):
    return ":".join("%02X" % byte for byte in reversed(address))


# ---- the robot's end ---------------------------------------------------------------------------------------
HEARTBEAT_TIMEOUT_S = 0.3   # as the board: the remote says where its button is 50 times a second
SESSION_PERIOD_S = 5.0      # as the board (session_period_ms)


def describe(remote):
    stop = ["button OUT", "button IN", "button WIRING FAULT"][remote["stop"]]
    extra = "".join(", " + name for name in ("docked", "charging") if remote[name]) + (", PAUSE held" if remote["power_request"] else "")
    return "%s, pause presses %d, cell %d mV (level %d)%s" % (stop, remote["pause_presses"], remote["cell_mv"], remote["cell_level"], extra)


class Robot:
    """What the board decides, in small (ControllerLogic has all of it): no remote, or its red
    button in, is STOP and takes RUN away; the button out is PAUSE until PAUSE is pressed, and each
    press after that toggles PAUSE and RUN. And the session: a random number in every status frame
    that the remote has to make its heartbeats with, a new one every SESSION_PERIOD_S, with the one
    before it good until the remote is heard with the new one, for one more period at the most."""

    def __init__(self, key, now):
        self.key = key
        self.session, self.last_counter, self.session_since = self.new_session(), 0, now
        self.previous, self.previous_counter = 0, 0     # the session before, 0: none
        self.silent = False
        self.heard_at = None        # when the last good heartbeat came
        self.remote = None          # what it said
        self.rssi = 0
        self.paused, self.presses, self.was_fresh = True, 0, False
        self.state, self.faults = STOPPED, 0
        self.taken = 0

    def new_session(self):
        """never 0, which is no session, and never the one before"""
        while True:
            session = struct.unpack("<I", os.urandom(4))[0]
            if session not in (0, getattr(self, "session", 0)):
                return session

    def fresh(self, now):
        return self.heard_at is not None and now - self.heard_at < HEARTBEAT_TIMEOUT_S

    def heard(self, frame, rssi, now):
        """A frame from the air; True if it was a heartbeat of our remote, for this session, and new"""
        taken = take_heartbeat(self.key, self.session, self.last_counter, frame)
        if taken is not None:
            self.last_counter, self.previous = taken["counter"], 0     # the remote has the new one
        elif self.previous != 0:
            taken = take_heartbeat(self.key, self.previous, self.previous_counter, frame)
            if taken is not None:
                self.previous_counter = taken["counter"]
        if taken is None:
            return False
        self.remote, self.heard_at, self.rssi = taken, now, rssi
        self.taken += 1
        return True

    def update(self, now):
        fresh = self.fresh(now)
        # PAUSE pressed: a change of the remote's count, while it is heard
        pressed = fresh and self.was_fresh and self.remote["pause_presses"] != self.presses
        if fresh:
            self.presses = self.remote["pause_presses"]
        self.was_fresh = fresh
        # a wire off the red button: stopped as with the button in, and said as a fault
        self.faults = FAULT_STOP_WIRING if fresh and self.remote["stop"] == STOP_BROKEN else 0
        if not fresh or self.remote["stop"] != STOP_RUN:
            self.state, self.paused = STOPPED, True
        else:
            if pressed:
                self.paused = not self.paused
            self.state = PAUSED if self.paused else RUNNING
        # A new session number every few seconds, with the one before still good for a remote that
        # has not heard of it yet: a heartbeat that somebody kept back is soon worth nothing. And one
        # at once, with nothing from before, when the remote has been silent for a second: a remote
        # that started again and counts from 1 is taken
        silent = self.heard_at is not None and now - self.heard_at > 1.0
        if silent and not self.silent:
            self.session, self.last_counter, self.session_since = self.new_session(), 0, now
            self.previous = 0
        elif now - self.session_since >= SESSION_PERIOD_S:
            self.previous, self.previous_counter = self.session, self.last_counter
            self.session, self.last_counter, self.session_since = self.new_session(), 0, now
        self.silent = silent

    def status_frame(self, now, battery_cv):
        fresh = self.fresh(now)
        return make_status_frame(self.key, self.session, self.state, faults=self.faults, bus_on=self.state in (PAUSED, RUNNING),
                                 computer_on=True, remote_linked=fresh, remote_docked=bool(fresh and self.remote["docked"]),
                                 battery_cv=battery_cv, bus_cv=battery_cv if self.state in (PAUSED, RUNNING) else 0)

    def line(self, now):
        """What a person wants to know, and what of it makes a new line worth printing"""
        if not self.fresh(now):
            return "remote: not heard  ->  robot " + STATES[self.state], (self.state, None)
        r = self.remote
        return ("remote: %s, %d dBm  ->  robot %s" % (describe(r), self.rssi, STATES[self.state]),
                (self.state, (r["stop"], r["pause_presses"], r["power_request"], r["docked"], r["charging"], r["cell_level"])))


def run(arguments):
    key_bytes = bytes.fromhex(arguments.key) if arguments.key else os.urandom(16)
    if len(key_bytes) != 16:
        sys.exit("the key is 32 hex digits")
    adapter = Adapter(arguments.hci)
    own = adapter.address()
    print("this end: hci%d, %s" % (arguments.hci, address_text(own)))
    print("at the remote's console:   pair %s %s" % (address_text(own), key_bytes.hex()))
    print("(then press its PAUSE button: it listens for 30 s after a press)")
    start = time.monotonic()
    robot = Robot(Aes128(key_bytes), start)
    said = None                 # what was printed last
    sent_at = counted_at = None
    others = 0
    try:
        adapter.scan()
        print("listening%s" % (" (the adapter's newer, extended commands)" if adapter.extended else ""), flush=True)
        while True:
            now = time.monotonic()
            robot.update(now)
            if sent_at is None or now - sent_at >= 0.1:
                data = advertisement(robot.status_frame(now, arguments.battery))
                if sent_at is None:
                    adapter.advertise(data, 100)
                else:
                    adapter.advertising_data(data)
                sent_at = now
            line, shown = robot.line(now)
            if shown != said:
                print("%8.2f  %s" % (now - start, line), flush=True)
                said = shown
            if arguments.verbose and (counted_at is None or now - counted_at >= 1.0):
                print("          heartbeats taken %d, other advertisements %d" % (robot.taken, others), flush=True)
                counted_at = now
            for _address, data, rssi in adapter.reports(0.02):
                frame = manufacturer_data(data)
                if frame is None or not robot.heard(frame, rssi, time.monotonic()):
                    others += 1
    except KeyboardInterrupt:
        pass
    finally:
        adapter.stop()
        adapter.close()
    print("heartbeats taken: %d" % robot.taken)


def listen(arguments):
    """Every sender of advertisements with our kind of manufacturer data, whatever its key: shows
    that this adapter hears, and a remote that only beacons (17 bytes, the first four counting up)"""
    adapter = Adapter(arguments.hci)
    print("this end: hci%d, %s; listening for %g s" % (arguments.hci, address_text(adapter.address()), arguments.listen))
    seen, ours = {}, {}
    try:
        adapter.scan()
        end = time.monotonic() + arguments.listen
        while time.monotonic() < end:
            for address, data, strength in adapter.reports(0.1):
                seen[address] = seen.get(address, 0) + 1
                frame = manufacturer_data(data)
                if frame is not None:
                    if address not in ours:
                        print("%s  %d dBm  %d bytes: %s" % (address_text(address), strength, len(frame), frame.hex()), flush=True)
                    ours[address] = ours.get(address, 0) + 1
    except KeyboardInterrupt:
        pass
    finally:
        adapter.stop()
        adapter.close()
    print("advertisements heard: %d from %d addresses; with manufacturer data of company 0xFFFF (ours, and anybody's who tests): %d from %d" %
          (sum(seen.values()), len(seen), sum(ours.values()), len(ours)))


def main():
    parser = argparse.ArgumentParser(description="The robot's end of the e-stop remote's radio link, for the bench")
    parser.add_argument("--hci", type=int, default=0, help="the adapter: 0 is hci0")
    parser.add_argument("--key", help="the pairing key, 32 hex digits (default: a new one)")
    parser.add_argument("--battery", type=int, default=3800, help="the battery voltage to tell the remote, V / 100")
    parser.add_argument("--listen", type=float, metavar="SECONDS", help="only listen, and print who sends our kind of advertisement")
    parser.add_argument("--verbose", action="store_true", help="a count every second")
    parser.add_argument("--self-test", action="store_true", help="check the frames and the CMAC, no radio")
    arguments = parser.parse_args()

    # Stopped by a signal (also when started in the background, where an interrupt is ignored
    # otherwise): the same way out as Ctrl-C, which switches the adapter's scanning and advertising off
    def stop(_number, _frame):
        raise KeyboardInterrupt
    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    if arguments.self_test:
        self_test()
    elif arguments.listen:
        listen(arguments)
    else:
        run(arguments)


if __name__ == "__main__":
    main()
