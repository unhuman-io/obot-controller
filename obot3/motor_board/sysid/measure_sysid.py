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
def take(name, command, channels, samples, settle=.6, **k):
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
    text("host_timeout=0.5"); text("probe_period=0"); send(motor.ModeDesired.ClearFaults); time.sleep(.1); errors()
    if "noise" in sets:
        take("noise/open", (OPEN,), ["i_a", "i_b", "i_c", "encoder"], 4096)
        for v in (0, 3):
            take("noise/v%d" % v, (V, v), ["i_a", "i_b", "i_c", "encoder"], 4096)
            take("noise/slow%d" % v, (V, v), ["i_q_desired", "i_q", "v_q", "encoder"], 4096, decimation=10)
    if "current" in sets:
        for axis, v in (("i_d", "v_d"), ("i_q", "v_q")):
            for k in range(4):
                take("current/%s%d" % (axis, k), (V, 0), ["excitation", axis, v, "vbus"], 4096, test=(axis, 2.0), lead=1000 + 4096 * k)
    if "kt" in sets:
        for v in (-6, -4.5, -3, -1.5, -.75, .75, 1.5, 3, 4.5, 6):
            take("kt/%g" % v, (V, v), ["i_d", "i_q", "v_d", "v_q", "encoder"], 3200, settle=1.0, decimation=32)      # 2 s
    if "mech" in sets:
        for v in (0, 2):
            take("mech/slow%d" % v, (V, v), ["excitation", "i_q_desired", "i_q", "encoder"], 4096, decimation=50, hold=250, test=("i_q", 1.0), lead=5000)
            take("mech/fast%d" % v, (V, v), ["excitation", "i_q_desired", "i_q", "encoder"], 4096, decimation=5, hold=10, test=("i_q", 2.0), lead=5000)
    if "coast" in sets:
        for v in (6, -6):
            hold(1.5, V, v)
            r.start(["encoder", "i_q"], 8000, decimation=50)        # 8 s
            send(OPEN)
            while not r.done(): time.sleep(.05); send(OPEN)
            for n, x in r.data().items(): data["coast/%g/%s" % (v, n)] = np.array(x)
finally:
    send(OPEN); text("record=0"); text("host_timeout=0.2"); text("probe_period=60")
    data["cpr"] = np.array(1 << 24)
    data["phase_volts"] = np.array(1)           # v_d, v_q are peak volts of a phase. Recordings without this have 3/2 of them
    for n in ("t_exec_fastloop_max", "t_exec_mainloop_max", "mcrc_cnt", "vbus", "Tmicro", "ikp", "iki", "vvel_filter", "voutput_filter", "name"): print(n, text(n).strip("\0\n"), end="  ")
    np.savez_compressed(out, **data); print("\nsaved", len(data), "arrays; error", text("error").strip("\0\n"))
