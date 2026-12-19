"""The recorder of a motor_board firmware, from the host: high rate readings of
its signals, or of any static variable, with or without a test signal.

    recorder = Recorder(text)       text(request) returns the answer of the text api
    data = recorder.record(["i_d", "v_d"], samples=8000, test=("i_d", 1.0))
    data["i_d"]                     a list, one value per pwm period (50 kHz)

A channel is the name of a signal (the request "recorder" lists them), or
(name, address, type) with an address from the elf file and the type as the
struct module has it: f, i or I.
"""
import struct
import time

RATE = 50000
WORDS = 16384
AXES = {"i_d": 1, "i_q": 2, "v_q": 3}
SHAPES = {"prbs": 0, "square": 1}


class Recorder:
    def __init__(self, text):
        self.text = text
        self.block, self.signals = {}, {}
        for line in text("recorder").strip("\0\n").split("\n"):
            name, address, last = line.split()
            if last.isdigit():
                self.block[name] = int(address), int(last)
            else:
                self.signals[name] = int(address), last

    # memory, over the gdb requests
    def read(self, address, words):
        data = b""
        while len(data) < 4 * words:
            answer = self.text("$m%x,%x" % (address + len(data), min(256, 4 * words - len(data)))).strip("\0\n")
            if not answer or answer[0] == "E":
                raise IOError("no memory at %#x: %s" % (address + len(data), answer))
            data += bytes.fromhex(answer)
        return data

    def write(self, address, data):
        for i in range(0, len(data), 4):
            answer = self.text("$M%x,4:%s" % (address + i, data[i:i + 4].hex())).strip("\0\n")
            if answer != "OK":
                raise IOError("%#x can not be written: %s" % (address + i, answer))

    def start(self, channels, samples, decimation=1, lead=0, test=None, shape="prbs", hold=1, offset=0.0, on_alignment=False):
        """test: (axis, amplitude). lead: pwm periods with the test signal before the first sample."""
        if len(channels) > 8:                   # config has room for 8, and the state is behind it
            raise ValueError("8 channels at the most")
        self.channels = [(c, *self.signals[c]) if isinstance(c, str) else c for c in channels]
        self.samples, self.decimation = samples, decimation
        self.text("record=0")
        addresses = [address for _, address, _ in self.channels]
        self.write(self.block["config"][0], struct.pack("<5I", len(addresses), decimation, samples, lead, on_alignment) +
                   struct.pack("<%dI" % len(addresses), *addresses))
        axis, amplitude = test or (None, 0.0)
        self.write(self.block["test_signal"][0], struct.pack("<3I2f", AXES[axis] if axis else 0, SHAPES[shape], hold, amplitude, offset))
        answer = self.text("record").strip("\0\n")
        if answer != "ok":
            raise ValueError(answer)

    def done(self):
        return int(self.text("record_count")) >= self.samples

    def data(self):
        raw = self.read(self.block["buffer"][0], self.samples * len(self.channels))
        rows = struct.iter_unpack("<" + "".join(kind for _, _, kind in self.channels), raw)
        return dict(zip([name for name, _, _ in self.channels], map(list, zip(*rows))))

    def record(self, channels, samples, meanwhile=None, **settings):
        """meanwhile() is called until it is done: for a host that has to go on with its commands."""
        self.start(channels, samples, **settings)
        end = time.time() + 2 + (samples * self.decimation + settings.get("lead", 0)) / RATE
        while not self.done():
            if time.time() > end:
                raise IOError("the recorder does not end: state " + self.text("record_state"))
            if meanwhile:
                meanwhile()
            time.sleep(0.005)
        return self.data()
