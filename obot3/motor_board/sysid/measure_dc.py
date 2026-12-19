"""Voltage against a steady d current at standstill, for the resistance and the deadband's error:
    measure_dc.py <usb path> <out.npz>      The wheel holds still at speed 0. Needs numpy 1.13 only."""
import glob, sys, time
import numpy as np
import motor

sys.path.insert(0, __file__.rsplit("/", 2)[0] if "/" in __file__ else "..")
from recorder import Recorder
path, out = sys.argv[1:3]
T = glob.glob("/sys/bus/usb/devices/%s:1.0/text_api" % path)[0]
def text(request):
    with open(T, "w") as f: f.write(request)
    with open(T) as f: return f.read()
manager = motor.MotorManager(); manager.get_motors_by_path([path]); manager.set_auto_count()
V, OPEN = motor.ModeDesired.Velocity, motor.ModeDesired.Open
def send(mode, velocity=0.0):
    c = motor.Command(); c.mode_desired = mode; c.velocity_desired = velocity; manager.write([c]); manager.read()
def hold(seconds):
    end = time.time() + seconds
    while time.time() < end: send(V); time.sleep(.002)
r = Recorder(text); data = {}; start = None
channels = ["i_a", "i_b", "i_c", "i_d", "i_q", "v_d", "v_q", "vbus"]
def level(name, current, samples=1000, decimation=7, lead=10000):      # 0.2 s to settle, then 0.14 s
    global start
    r.start(channels, samples, decimation=decimation, lead=lead, test=("i_d", 0.0), offset=current)
    end = time.time() + 3
    while not r.done():
        if time.time() > end: raise RuntimeError("not done")
        send(V); time.sleep(.002)
    if int(text("error").strip("\0\n")): raise RuntimeError("error " + text("error"))
    send(V)
    address, n = r.block["buffer"][0], samples * len(channels)
    blob = b""
    while len(blob) < 4 * n:
        blob += bytes.fromhex(text("$m%x,%x" % (address + len(blob), min(256, 4 * n - len(blob)))).strip("\0\n")); send(V)
    m = np.frombuffer(blob, np.float32).reshape(-1, len(channels))
    data[name] = m; position = float(text("motor_position").strip("\0\n"))
    if start is None: start = position
    if abs(position - start) > .15: raise RuntimeError("it moves")
    print("%-12s i_d %7.3f v_d %7.4f v_q %7.4f  ia %6.2f ib %6.2f ic %6.2f  vbus %.2f position %.4f" % ((name,) + tuple(m[:, channels.index(k)].mean() for k in ("i_d", "v_d", "v_q", "i_a", "i_b", "i_c", "vbus")) + (position,)), flush=True)
try:
    text("host_timeout=0.5"); text("probe_period=0"); send(motor.ModeDesired.ClearFaults); time.sleep(.1); hold(.5)
    for n, current in enumerate((0, .1, .25, .5, .75, 1, 1.5, 2, 3, 4, 5, 0, -.1, -.25, -.5, -.75, -1, -1.5, -2, -3, -4, -5, 0, 2, 4)): level("%02d/%g" % (n, current), current)
finally:
    send(OPEN); text("record=0"); text("host_timeout=0.2"); text("probe_period=60")
    data["phase_volts"] = np.array(1)           # v_d, v_q are peak volts of a phase. Recordings without this have 3/2 of them
    data["position"] = np.array([float(text("motor_position").strip("\0\n"))]); data["tmicro"] = np.array([float(text("Tmicro").strip("\0\n"))])
    np.savez_compressed(out, **data); print("error", text("error").strip("\0\n"), "electrical position", text("electrical_zero").strip("\0\n"), text("menc").strip("\0\n"))
