"""Recordings of one wheel for its identification, the wheel off the ground:
    PYTHONPATH=/usr/share/motor-realtime python3 measure_sysid.py <usb path> <out.npz> [set ...]
Sets: noise current kt mech loop coast. Stops at the first error, and leaves the motor open."""
import glob, sys, time
import numpy as np
import motor

sys.path.insert(0, __file__.rsplit("/", 2)[0] if "/" in __file__ else "..")
from recorder import Recorder

path, out = sys.argv[1:3]
sets = sys.argv[3:] or ["noise", "current", "kt", "mech", "coast"]
T = glob.glob("/sys/bus/usb/devices/%s:1.0/text_api" % path)[0]
def text(request):
    with open(T, "w") as f: f.write(request)
    with open(T) as f: return f.read()
manager = motor.MotorManager()
manager.get_motors_by_path([path])
manager.set_auto_count()
V, OPEN = motor.ModeDesired.Velocity, motor.ModeDesired.Open
def send(mode, velocity=0.0, current=0.0):
    c = motor.Command(); c.mode_desired = mode; c.velocity_desired = velocity; c.current_desired = current
    manager.write([c]); manager.read()
def hold(seconds, *a):
    end = time.time() + seconds
    while time.time() < end: send(*a); time.sleep(.002)
def errors():
    e = int(text("error").strip("\0\n"))
    if e: raise RuntimeError("error %x, fault_phase %s" % (e, text("fault_phase")))
r = Recorder(text)
data = {}
last = ['']
def take(name, command, channels, samples, settle=.6, **k):
    last[0] = name
    hold(settle, *command)
    r.start(channels, samples, **k)
    end = time.time() + 3 + (samples * k.get("decimation", 1) + k.get("lead", 0)) / 50000.
    while not r.done():
        if time.time() > end: raise RuntimeError("not done")
        send(*command); time.sleep(.002)
    errors(); t = time.time()
    send(OPEN)                                  # nothing to keep up while it is read
    for n, v in r.data().items():
        data["%s/%s" % (name, n)] = np.array(v, dtype=np.int32 if isinstance(v[0], int) else np.float32)
    print("%-16s read in %.2f s" % (name, time.time() - t), flush=True)
try:
    text("host_timeout=0.5"); send(motor.ModeDesired.ClearFaults); time.sleep(.1); errors()
    def moved():
        e = [data[k] for k in data if k.endswith("/encoder") and k.startswith(last[0])][0].astype(np.int64)
        p = np.cumsum(np.r_[0, (np.diff(e) + (1 << 24)) % (2 << 24) - (1 << 24)]) * 2 * np.pi / (1 << 24)
        print("    moved %.3f rad, at the most %.3f" % (p[-1] - p[0], np.ptp(p)), flush=True)
        if np.ptp(p) > .3: raise RuntimeError("it moves")
    hold(.5, V, 0)
    take("noise/v0", (V, 0), ["i_a", "i_b", "i_c", "encoder"], 4096); moved()
    take("noise/slow0", (V, 0), ["i_q_desired", "i_q", "v_q", "encoder"], 4096, decimation=10); moved()
    for k, (kind, decimation, hold_steps, amplitude) in enumerate((("fast", 5, 10, 1.0), ("slow", 50, 250, 1.0), ("fast", 5, 10, 2.0), ("slow", 50, 250, 2.0), ("fast", 5, 10, 2.0))):
        take("mech/%s_%g_%d" % (kind, amplitude, k), (V, 0), ["excitation", "i_q_desired", "i_q", "encoder"], 4096, decimation=decimation, hold=hold_steps, test=("i_q", amplitude), lead=5000 + 4000 * k); moved()
finally:
    send(OPEN); text("record=0"); text("host_timeout=0.2")
    data["cpr"] = np.array(1 << 24)
    for n in ("t_exec_fastloop_max", "t_exec_mainloop_max", "mcrc_cnt", "vbus", "Tmicro", "ikp", "iki", "vvel_filter", "voutput_filter", "name"): print(n, text(n).strip("\0\n"), end="  ")
    np.savez_compressed(out, **data); print("\nsaved", len(data), "arrays; error", text("error").strip("\0\n"))
