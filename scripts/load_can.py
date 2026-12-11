#! /usr/bin/env python3
"""Loads a binary into the flash of a node through its bootloader.

With the obot3 bootloaders (obot3/bootloader/bootloader_protocol.h) the range is
erased, written with a reply per request, and compared by crc. The earlier
bootloader (motorlib/bootloader/stm32g4) does not answer: it gets the frames at
a rate it can keep up with, and nothing is checked.

The node is one on the can bus (--can_id), one behind such a node (--route:
the power board's radio processor is 1 behind its main controller, the remote
on the dock 2), or one on a serial port (--serial: the radio processors'
bootloader on ST's card, through the STLINK's serial port).

A node that runs its application is sent into the bootloader first, and the
node is reset after the load, which starts what was loaded. With --stay it is
left in the bootloader. A node says what it runs in its reply to an obot enum
request and takes the bootloader's ENTER request, so none of this needs the
text api; firmware from before that is asked and sent there by text.

example usage:
  load_can.py --can_id 2 --address 0x8002000 --file build/gcc/obot3/obot3_tmotor_driver.bin
  load_can.py --can_id 2 --address 0x8060000 --file tmotor_driver_param.bin
  load_can.py --can_id 0x70 --route 1 --address 0x8004000 --file build/gcc/obot3/power_radio.bin
  load_can.py --can_id 0x70 --route 2 --address 0x8004000 --file build/gcc/obot3/power_remote.bin
  load_can.py --serial /dev/ttyACM0 --address 0x8004000 --file build/gcc/obot3/power_remote_evb.bin
"""

import argparse
import os
import select
import socket
import struct
import sys
import time
import zlib

CAN_RAW_FD_FRAMES = getattr(socket, "CAN_RAW_FD_FRAMES", 5)
CANFD_BRS = 1
CANFD_FRAME = struct.Struct("<IBB2x64s")

# obot can ids: message << 7 | address
OBOT_COMMAND, OBOT_STATUS, OBOT_ASCII, OBOT_ASCII_RESPONSE, OBOT_ENUM = 1, 3, 4, 5, 15
ENUM_RESPONSE = struct.Struct("<2s6s2sHI20s8sBxH")    # motor_messages.h EnumResponse
BOARD_RESET = 255   # MotorCommand mode_desired

INFO, ERASE, WRITE, READ, CRC, RESET, ENTER = 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16
REPLY = 0x80
NO_ROUTE, APPLICATION = 5, 6
STATUS = {1: "bad command", 2: "bad range", 3: "flash error", 4: "verify error",
          NO_ROUTE: "the node passes nothing on", APPLICATION: "the node runs its application"}
ERASE_SECONDS_PER_PAGE = 0.05   # 25 ms typical
SERIAL_START, SERIAL_REQUEST, SERIAL_REPLY = 0xA5, 0x10, 0x11


def crc16(data):
    """CCITT, from 0xFFFF: the check of a serial frame."""
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021 if crc & 0x8000 else crc << 1) & 0xFFFF
    return crc


def serial_frame(kind, payload):
    frame = bytes([SERIAL_START, kind, len(payload)]) + payload
    return frame + struct.pack("<H", crc16(frame))


class SerialFrames:
    """Takes the frames out of the bytes of a serial port: feed() gives the payloads of those of one kind."""

    def __init__(self, kind):
        self.kind = kind
        self.buffer = bytearray()

    def feed(self, data):
        self.buffer += data
        payloads = []
        while True:
            start = self.buffer.find(SERIAL_START)
            if start < 0:
                self.buffer.clear()
                break
            del self.buffer[:start]
            if len(self.buffer) < 3:
                break
            length = self.buffer[2]
            if length > 64:
                del self.buffer[:1]
                continue
            if len(self.buffer) < length + 5:
                break
            frame = bytes(self.buffer[:length + 5])
            if crc16(frame[:-2]) == struct.unpack("<H", frame[-2:])[0]:
                del self.buffer[:length + 5]
                if frame[1] == self.kind:
                    payloads.append(frame[3:-2])
            else:
                del self.buffer[:1]     # not a frame: its start byte was data, or noise
        return payloads


class BootloaderError(Exception):
    status = value = None      # of the reply, when a reply is what it is about


class NoReply(BootloaderError):
    pass


class Bootloader:
    def __init__(self, can_id=None, interface="can0", route=0, serial=None):
        self.route = route
        self.sequence = 0
        self.serial = None
        self.socket = None
        self.reply_id = None        # (a serial port has nothing but replies)
        if serial is not None:
            import termios
            self.serial = os.open(serial, os.O_RDWR | os.O_NOCTTY)
            attributes = termios.tcgetattr(self.serial)
            attributes[0] = attributes[1] = attributes[3] = 0                       # raw: nothing changed either way
            attributes[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
            attributes[4] = attributes[5] = termios.B115200
            attributes[6][termios.VMIN] = attributes[6][termios.VTIME] = 0
            termios.tcsetattr(self.serial, termios.TCSANOW, attributes)
            termios.tcflush(self.serial, termios.TCIOFLUSH)
            self.frames = SerialFrames(SERIAL_REPLY)
            self.waiting = []
            return
        self.request_id = OBOT_COMMAND << 7 | can_id
        self.reply_id = OBOT_STATUS << 7 | can_id
        self.text_id = OBOT_ASCII << 7 | can_id
        self.text_reply_id = OBOT_ASCII_RESPONSE << 7 | can_id
        self.enum_id = OBOT_ENUM << 7 | can_id
        self.socket = socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW)
        self.socket.setsockopt(socket.SOL_CAN_RAW, CAN_RAW_FD_FRAMES, 1)
        self.socket.setsockopt(socket.SOL_CAN_RAW, socket.CAN_RAW_FILTER,
                               struct.pack("<IIIIII", self.reply_id, 0x7FF, self.text_reply_id, 0x7FF, self.enum_id, 0x7FF))
        self.socket.bind((interface,))

    @property
    def direct(self):
        """The node itself is on the can bus: it has the obot enum and text api, and takes a request ahead."""
        return self.serial is None and self.route == 0

    def send(self, payload, can_id=None):
        if self.serial is not None:
            os.write(self.serial, serial_frame(SERIAL_REQUEST, payload))
            return
        self.socket.send(CANFD_FRAME.pack(self.request_id if can_id is None else can_id, len(payload), CANFD_BRS, payload))

    def receive(self, can_id, timeout):
        """The next frame with this id (on a serial port: the next reply): its data, or None after the timeout."""
        deadline = time.monotonic() + timeout
        if self.serial is not None:
            while not self.waiting and (remaining := deadline - time.monotonic()) > 0:
                if select.select([self.serial], [], [], remaining)[0]:
                    self.waiting += self.frames.feed(os.read(self.serial, 4096))
            return self.waiting.pop(0) if self.waiting else None
        while (remaining := deadline - time.monotonic()) > 0:
            self.socket.settimeout(remaining)
            try:
                frame = self.socket.recv(CANFD_FRAME.size)
            except socket.timeout:
                break
            frame_id, length, _, data = CANFD_FRAME.unpack(frame.ljust(CANFD_FRAME.size, b"\0"))
            if frame_id & 0x7FF == can_id:
                return data[:length]
        return None

    def text(self, request, timeout=0.1):
        """The obot text api, which applications and bootloaders answer: the reply, or None without one."""
        self.send(request.encode() + b"\0", self.text_id)
        reply = self.receive(self.text_reply_id, timeout)
        return None if reply is None else reply.split(b"\0")[0].decode(errors="replace")

    def enum(self, timeout=0.1):
        """The node's EnumResponse as a tuple, or None from a node that has none."""
        self.send(b"", self.enum_id)
        reply = self.receive(self.enum_id, timeout)
        if reply is None or len(reply) < ENUM_RESPONSE.size:
            return None
        return ENUM_RESPONSE.unpack_from(reply)

    def name(self, timeout=0.1, tries=3):
        for _ in range(tries):
            if (enum := self.enum(timeout)) is not None:
                return enum[5].split(b"\0")[0].decode(errors="replace")
            if (name := self.text("name", timeout)) is not None:
                return name
        return None

    def running(self, tries=2):
        """What the node says it runs, by an INFO request: "bootloader", "application", or None without a reply."""
        try:
            self.request(INFO, tries=tries, timeout=self.timeout)
        except NoReply:
            return None
        except BootloaderError as error:
            if error.status == APPLICATION:
                return "application"
            raise
        return "bootloader"

    def enter(self):
        """Gets a node that runs an application into its bootloader."""
        if not self.direct:
            return self.enter_by_request()
        name = self.name()
        if name is None:
            raise BootloaderError("the node does not answer")
        if name == "bootloader":
            return
        print(f"node is '{name}': resetting it into the bootloader")
        try:
            self.request(ENTER, tries=1)                                # obot3 applications
        except NoReply:
            self.text("go_to_bootloader=b007")                          # those from before ENTER
            self.text("reset")
            self.send(struct.pack("<IB59x", 0, BOARD_RESET))            # obot_g474 applications
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            if self.name(tries=1) == "bootloader":
                return
        raise BootloaderError(f"the node did not get to its bootloader, it is '{self.name()}'")

    def enter_by_request(self):
        """The same for a node behind others, or on a serial port: it has only the bootloader's requests."""
        if self.route != 0:
            # the node on the bus has to be an application that passes requests on: an earlier one,
            # or a bootloader, would take what is meant for the node behind it as its own
            route, self.route = self.route, 0
            try:
                self.request(INFO, tries=2, timeout=0.05)
                first = "its bootloader"
            except NoReply:
                first = None
            except BootloaderError as error:
                first = "application" if error.status == APPLICATION and error.value >= 2 else "an application that passes nothing on"
            finally:
                self.route = route
            if first != "application":
                raise BootloaderError("the node on the bus does not answer" if first is None else
                                      f"the node on the bus runs {first}: nothing gets through it")
        state = self.running()
        if state is None and self.serial is not None:
            # ST's card: the application has a console on this port
            os.write(self.serial, b"\r\nboot\r\n")
            print("no reply: sent the console's 'boot'")
            time.sleep(0.5)
            self.waiting.clear()
            state = self.running(tries=4)
        if state is None:
            raise BootloaderError("the node does not answer")
        if state == "application":
            print("node runs its application: resetting it into the bootloader")
            self.request(ENTER, tries=2, timeout=self.timeout)
            deadline = time.monotonic() + 3
            while (state := self.running(tries=1)) != "bootloader":
                if time.monotonic() > deadline:
                    raise BootloaderError("the node did not get to its bootloader")

    def run(self):
        """Resets the node, which starts the application. Returns its name then."""
        if not self.direct:
            self.request(RESET, tries=2, timeout=self.timeout)
            time.sleep(0.5)
            return self.running(tries=3)
        try:
            self.request(RESET, tries=1)
        except NoReply:
            self.text("reset")      # the earlier bootloader, which doesn't reply to it either
        time.sleep(0.3)
        return self.name()

    def start(self, command, address=0, length=0, data=b""):
        """Sends a request. What it returns is for reply()."""
        self.sequence = (self.sequence + 1) & 0xFF
        payload = struct.pack("<BBBBI", command, self.sequence, length, self.route, address) + data
        self.send(payload)
        return command, self.sequence, address, payload

    def reply(self, request, timeout=0.1, tries=3):
        """The reply to a request: (value, data). The request is repeated if no reply comes."""
        command, request_sequence, address, payload = request
        for attempt in range(tries):
            if attempt != 0:
                self.send(payload)
            deadline = time.monotonic() + timeout
            while (remaining := deadline - time.monotonic()) > 0:
                reply = self.receive(self.reply_id, remaining)
                if reply is None or len(reply) < 8:
                    continue
                reply_command, sequence, status, reply_length, value = struct.unpack_from("<BBBBI", reply)
                if reply_command != command | REPLY or sequence != request_sequence:
                    continue    # the reply to something earlier
                if status != 0:
                    error = BootloaderError(f"{STATUS.get(status, status)} on command 0x{command:02x} "
                                            f"at 0x{address:08x}, value 0x{value:x}")
                    error.status, error.value = status, value
                    raise error
                return value, reply[8:8 + reply_length]
        raise NoReply(f"no reply to command 0x{command:02x} at 0x{address:08x}")

    def request(self, command, address=0, length=0, data=b"", timeout=0.1, tries=3):
        """One request and its reply: (value, data)."""
        return self.reply(self.start(command, address, length, data), timeout, tries)

    @property
    def timeout(self):
        """For the reply to a request that takes no time: each node on the way adds some."""
        return 0.1 if self.direct else 0.3

    def info(self):
        version, data = self.request(INFO, tries=2, timeout=0.05 if self.direct else self.timeout)
        application_address, flash_end, page_size, max_data = struct.unpack("<IIII", data[:16])
        write_size = struct.unpack("<I", data[16:20])[0] if len(data) >= 20 else 8
        return version, application_address, flash_end, page_size, max_data, write_size

    def load(self, address, data, verbose=False):
        version, application_address, flash_end, page_size, max_data, write_size = self.info()
        if address % write_size != 0:
            raise BootloaderError(f"the address has to be a multiple of {write_size}")
        if verbose:
            print(f"protocol {version}, application flash 0x{application_address:08x} to 0x{flash_end:08x}, "
                  f"{page_size} byte pages")
        t_start = time.monotonic()
        erase_step = 8 * page_size
        for offset in range(0, len(data), erase_step):
            length = min(erase_step, len(data) - offset)
            pages = length // page_size + 2
            self.request(ERASE, address + offset, data=struct.pack("<I", length), timeout=self.timeout + pages * ERASE_SECONDS_PER_PAGE)
            print(".", end="", flush=True)
        t_erased = time.monotonic()
        step = max_data - max_data % write_size
        # One write ahead of the replies: a node on the can bus takes the next frame in while it
        # programs. Not to one behind others or on a serial port: there it is one request at a time.
        previous = None
        for offset in range(0, len(data), step):
            chunk = data[offset:offset + step]
            request = self.start(WRITE, address + offset, len(chunk), chunk)
            if not self.direct:
                self.reply(request, timeout=self.timeout)
                if offset % (64 * step) == 0:
                    print(".", end="", flush=True)
                continue
            if previous is not None:
                self.reply(previous)
            previous = request
        if previous is not None:
            self.reply(previous)
        t_written = time.monotonic()
        # (a processor without a crc unit works it out at some 1 MB/s)
        crc, _ = self.request(CRC, address, data=struct.pack("<I", len(data)), timeout=1 + len(data) / 200e3)
        print("")
        if crc != zlib.crc32(data):
            raise BootloaderError(f"crc 0x{crc:08x} of the flash is not the file's, 0x{zlib.crc32(data):08x}")
        print(f"erased in {t_erased - t_start:.2f} s, written in {t_written - t_erased:.2f} s "
              f"({len(data) / (t_written - t_erased) / 1000:.0f} kB/s), crc 0x{crc:08x} ok")

    def load_legacy(self, address, data, verbose=False):
        """The earlier bootloader: write frames of 32 bytes, with time for the erase at each page."""
        for offset in range(0, len(data), 32):
            chunk = data[offset:offset + 32]
            if verbose:
                print(f"Writing to address {address + offset:02x}: {chunk.hex()}")
            self.send(struct.pack("<BBxxI", 1, len(chunk), address + offset) + chunk)
            if offset % 0x800 == 0:
                if not verbose:
                    if offset != 0 and offset % 0x10000 == 0:
                        print("")
                    print(".", end="", flush=True)
                time.sleep(.03)     # max erase time 24.47 ms
            time.sleep(.0006)       # write time 32 bytes 320 us
        print("")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Load a binary through a bootloader, on the can bus or a serial port.")
    parser.add_argument("--can_id", type=lambda x: int(x, 0), help="CAN ID of the controller.")
    parser.add_argument("--route", type=int, default=0, help="Nodes between that one and the one to load: 0 is the node itself.")
    parser.add_argument("--serial", help="A serial port in place of the can bus, for a node with a serial bootloader.")
    parser.add_argument("--address", type=lambda x: int(x, 0), required=True, help="Load address")
    parser.add_argument("--file", type=argparse.FileType('rb'), required=True, help="Binary file to load.")
    parser.add_argument("--interface", default="can0", help="CAN interface.")
    parser.add_argument("--verbose", action="store_true", help="Enable verbose output.")
    parser.add_argument("--stay", action="store_true", help="Leave the node in the bootloader instead of resetting it after the load.")
    args = parser.parse_args()

    if (args.can_id is None) == (args.serial is None):
        parser.error("one of --can_id and --serial")
    if args.serial is not None and args.route != 0:
        parser.error("--route is for nodes behind one on the can bus")

    data = args.file.read()
    where = f"serial port {args.serial}" if args.serial is not None else \
        f"CAN ID: {args.can_id}" + (f", {args.route} behind it" if args.route else "")
    print(f"Loading file: {args.file.name} for {where} at address: 0x{args.address:07x}")
    print(f"Data length to load: {len(data)} bytes")
    bootloader = Bootloader(args.can_id, args.interface, args.route, args.serial)
    try:
        bootloader.enter()
        try:
            bootloader.info()
        except NoReply:
            if not bootloader.direct:
                raise
            print("no reply to the info request: loading as for the earlier bootloader, unchecked")
            bootloader.load_legacy(args.address, data, args.verbose)
        else:
            bootloader.load(args.address, data, args.verbose)
        if not args.stay:
            name = bootloader.run()
            if name is None and args.serial is not None:
                print("node does not answer after the reset (an application with its console on this port does not)")
            else:
                print("node does not answer after the reset" if name is None else f"node is '{name}' after the reset")
    except BootloaderError as error:
        print(f"\nfailed: {error}")
        sys.exit(1)
