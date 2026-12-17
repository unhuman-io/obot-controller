#!/usr/bin/env python3
"""The USB device of an obot3 board, by packets that motor_util does not send.

    test_usb_device.py 1-3.7        the board's USB path

Through usbfs, with nothing to install: descriptors in pieces, requests that the
device has to refuse, halts, and text replies that nobody reads. The usb_rt
kernel driver is taken off the board for the test and gets it back.
"""
import array
import ctypes
import fcntl
import os
import struct
import sys
import time


def _io(direction, number, size):
    return direction << 30 | size << 16 | ord("U") << 8 | number


class Control(ctypes.Structure):
    _fields_ = [("type", ctypes.c_uint8), ("request", ctypes.c_uint8), ("value", ctypes.c_uint16), ("index", ctypes.c_uint16),
                ("length", ctypes.c_uint16), ("timeout", ctypes.c_uint32), ("data", ctypes.c_void_p)]


class Bulk(ctypes.Structure):
    _fields_ = [("endpoint", ctypes.c_uint), ("length", ctypes.c_uint), ("timeout", ctypes.c_uint), ("data", ctypes.c_void_p)]


class Ioctl(ctypes.Structure):
    _fields_ = [("interface", ctypes.c_int), ("code", ctypes.c_int), ("data", ctypes.c_void_p)]


CONTROL, BULK, USBFS_IOCTL = _io(3, 0, ctypes.sizeof(Control)), _io(3, 2, ctypes.sizeof(Bulk)), _io(3, 18, ctypes.sizeof(Ioctl))
CLAIM, RELEASE, CLEAR_HALT = _io(2, 15, 4), _io(2, 16, 4), _io(2, 21, 4)
DISCONNECT, CONNECT = _io(0, 22, 0), _io(0, 23, 0)


class Device:
    def __init__(self, path):
        sysfs = f"/sys/bus/usb/devices/{path}/"
        bus, number = (int(open(sysfs + name).read()) for name in ("busnum", "devnum"))
        self.fd = os.open(f"/dev/bus/usb/{bus:03}/{number:03}", os.O_RDWR)

    def driver(self, code):
        fcntl.ioctl(self.fd, USBFS_IOCTL, Ioctl(0, code, None))

    def interface(self, code):
        fcntl.ioctl(self.fd, code, struct.pack("I", 0))

    def control(self, kind, request, value, index, length=0):
        """The data of a read, b"" for a write, None if the device refuses."""
        data = ctypes.create_string_buffer(max(length, 1))
        transfer = Control(kind, request, value, index, length, 1000, ctypes.addressof(data))
        try:
            count = fcntl.ioctl(self.fd, CONTROL, transfer)     # before data.raw, which is a copy
        except BrokenPipeError:
            return None
        return data.raw[:count]

    def write(self, endpoint, data):
        buffer = ctypes.create_string_buffer(data, len(data))
        return fcntl.ioctl(self.fd, BULK, Bulk(endpoint, len(data), 1000, ctypes.addressof(buffer)))

    def read(self, endpoint, length, timeout=1000):
        buffer = ctypes.create_string_buffer(length)
        count = fcntl.ioctl(self.fd, BULK, Bulk(0x80 | endpoint, length, timeout, ctypes.addressof(buffer)))
        return buffer.raw[:count]

    def ask(self, request):
        self.write(1, request)
        return self.read(1, 1000)


failures = []


def check(what, good, found=""):
    if not good:
        failures.append(what)
        print(f"FAILED: {what}: {found}")


def main():
    d = Device(sys.argv[1])
    try:
        d.driver(DISCONNECT)
    except OSError:
        pass                                    # there was none
    d.interface(CLAIM)
    try:
        # descriptors, whole and in pieces. One that ends with a full packet and is
        # shorter than what was asked for has an empty packet behind it.
        configuration = d.control(0x80, 6, 0x200, 0, 64)
        check("configuration", len(configuration) == 64 and struct.unpack_from("<H", configuration, 2)[0] == 64, configuration.hex())
        for length in (1, 9, 63, 64, 65, 128, 255):
            for _ in range(5):
                data = d.control(0x80, 6, 0x200, 0, length)
                check(f"{length} bytes of the configuration", data == configuration[:length], data and data.hex())
        version = d.control(0x80, 6, 0x304, 0x409, 255)
        check("version string", version[0] == len(version) > 64, version.hex())     # more than a packet
        check("get configuration", d.control(0x80, 8, 0, 0, 1) == b"\x01")
        check("status", d.control(0x80, 0, 0, 0, 2) == b"\x01\x00")

        # what it has not, with the next request answered as ever
        for request in ((0x80, 6, 0x600, 0, 10), (0x80, 6, 0x309, 0x409, 255), (0xC0, 0x55, 0, 0, 10)):
            check(f"refused: {request}", d.control(*request) is None)
            check("the request after it", d.control(0x80, 8, 0, 0, 1) == b"\x01")

        # DFU run time: no error, the application runs
        check("DFU status", d.control(0xA1, 3, 0, 1, 6) == bytes(6))

        # halts
        for endpoint in (0x81, 0x01, 0x82, 0x02):
            check(f"{endpoint:#x} runs", d.control(0x82, 0, 0, endpoint, 2) == b"\0\0")
            check(f"{endpoint:#x} halt", d.control(0x02, 3, 0, endpoint) == b"")
            check(f"{endpoint:#x} halted", d.control(0x82, 0, 0, endpoint, 2) == b"\1\0")
            fcntl.ioctl(d.fd, CLEAR_HALT, struct.pack("I", endpoint))
            check(f"{endpoint:#x} runs again", d.control(0x82, 0, 0, endpoint, 2) == b"\0\0")
        check("name after the halts", d.ask(b"name") == b"usb_board")

        # text: a reply that nobody reads is not the answer to the next request
        reference = d.ask(b"help")
        check("help", len(reference) > 64, reference)
        for request in (b"help", b"name", b"version") * 20:
            d.write(1, request)
            time.sleep(0.002)
            answer = d.ask(b"name")
            check(f"name after {request} that nobody read", answer == b"usb_board", answer)
        check("help again", d.ask(b"help") == reference)

        # the newest status, and the time stamp of a command in it: the board keeps up
        # with a read and a write one after the other
        statuses = array.array("I")
        start = time.monotonic()
        for n in range(1, 3001):
            d.write(2, struct.pack("<I", n) + bytes(60))    # mode 0: open
            status = d.read(2, 64)
            statuses.append(struct.unpack_from("<I", status, 4)[0])
        rate = 3000 / (time.monotonic() - start)
        behind = max(n - s for n, s in enumerate(statuses, 1))
        print(f"{rate:.0f} commands and statuses a second, a status is {behind} commands behind at the most")
        check("commands behind", behind <= 2, behind)
        # a status that has waited is not an old one
        clock = [0, 0]
        for i in range(2):
            time.sleep(0.2)
            clock[i] = struct.unpack_from("<I", d.read(2, 64))[0]
        elapsed = ((clock[1] - clock[0]) & 0xFFFFFFFF) / 170e6
        check("time between two statuses, 0.2 s apart", 0.19 < elapsed < 0.3, elapsed)
        check("commands received", int(d.ask(b"commands")) >= 3000)
        print("usb errors", d.ask(b"usb_errors").decode(), "resets", d.ask(b"usb_resets").decode(),
              "longest pass of the background", d.ask(b"background_cycles_max").decode(), "cycles")
    finally:
        d.interface(RELEASE)
        try:
            d.driver(CONNECT)
        except OSError:
            pass
    if failures:
        sys.exit(f"usb device: {len(failures)} failures")
    print("usb device: ok")


if __name__ == "__main__":
    main()
