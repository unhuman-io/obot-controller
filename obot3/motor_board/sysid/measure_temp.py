"""The winding's temperature on a wheel that holds still: measure_temp.py <usb path> <out.json>
Probes one after the other, then 5 A of d current for a minute, then probes while it cools."""
import glob, json, sys, time
import motor

sys.path.insert(0, __file__.rsplit("/", 2)[0] if "/" in __file__ else "..")
from recorder import Recorder
path, out = sys.argv[1:3]
T = glob.glob("/sys/bus/usb/devices/%s:1.0/text_api" % path)[0]
def text(request):
    with open(T, "w") as f: f.write(request)
    with open(T) as f: return f.read().strip("\0\n")
manager = motor.MotorManager(); manager.get_motors_by_path([path]); manager.set_auto_count()
V, OPEN = motor.ModeDesired.Velocity, motor.ModeDesired.Open
def send(mode):
    c = motor.Command(); c.mode_desired = mode; manager.write([c]); return manager.read()[0]
held = [None]
def hold(seconds):
    end = time.time() + seconds
    while time.time() < end:
        # speed 0 all the time, and the d current off at the first 4 mm of movement at the tyre
        p = send(V).motor_position
        if held[0] is None: held[0] = p
        if abs((p - held[0] + 6.2832) % 12.5664 - 6.2832) > .03:
            send(OPEN); text("record=0"); raise RuntimeError("it moves: %.3f rad" % (p - held[0]))
        time.sleep(.004)
rows, t0, start = [], time.time(), None
def check():
    global start
    e = int(text("error"))
    if e: raise RuntimeError("error %x" % e)
    p = float(text("motor_position")); start = p if start is None else start
    if abs(p - start) > .15: raise RuntimeError("it moves")
def probe(what):
    n = int(text("probes")); text("probe"); end = time.time() + 2
    while int(text("probes")) == n and time.time() < end: hold(.02)
    check()
    rows.append([what, time.time() - t0] + [float(text(k)) for k in ("resistance", "Tmotor", "Tmotor_deviation", "probes", "probe_result", "vbus", "Tmicro")])
    print("%-5s %5.1f s  %.5f ohm  Tmotor %.1f +- %.1f  probes %d result %d" % tuple(rows[-1][:7]), flush=True)
try:
    while text("phase") != "3": time.sleep(.1)
    text("host_timeout=0.5"); text("probe_period=0"); check(); hold(.5)
    for _ in range(8): probe("cold"); hold(.2)
    r = Recorder(text)
    r.start(["i_d", "v_d"], 600, decimation=5000, lead=0, test=("i_d", 0.0), offset=5.0)          # a minute
    while not r.done():
        hold(.2); check()
        if time.time() - t0 > 120: raise RuntimeError("does not end")
    d = r.data(); rows.append(["heat", time.time() - t0, d["i_d"], d["v_d"], float(text("Tmotor"))])
    print("heat  %5.1f s  v_d %.4f to %.4f V at %.2f A, Tmotor %.1f by the model" % (rows[-1][1], sum(d["v_d"][3:23]) / 20, sum(d["v_d"][-20:]) / 20, sum(d["i_d"][3:]) / len(d["i_d"][3:]), rows[-1][4]), flush=True)
    for pause in (0, 0, 1, 2, 3, 4, 5, 6, 8): hold(pause); probe("after")
finally:
    send(OPEN); text("record=0"); text("host_timeout=0.2"); text("probe_period=60")
    json.dump(rows, open(out, "w")); print("error", text("error"), {k: text(k) for k in ("name", "t_exec_fastloop_max", "t_exec_mainloop_max", "ikp", "iki", "vnotch", "vvel_filter")})
