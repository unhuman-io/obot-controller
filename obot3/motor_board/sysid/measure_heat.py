"""The warming and the cooling of a wheel's motor: measure_heat.py <usb path> <out.json> [amps=10] [minutes=20] [cool minutes=15] [deg C at the most=80]

A d current heats it while the velocity controller holds the wheel at 0. At that current the voltage tells the
winding's resistance all the time, 1 deg C is 6 mV at 10 A. While it cools a short pulse of the same current does.
It ends at once, with the motor open, when the wheel moves 4 mm, the winding gets too warm, or the resistance makes no sense."""
import glob, json, sys, time
import motor

sys.path.insert(0, __file__.rsplit("/", 2)[0] if "/" in __file__ else "..")
from recorder import Recorder
path, out = sys.argv[1:3]
amps, minutes, cool, hottest = [float(x) for x in (sys.argv[3:] + ["10", "20", "15", "80"][len(sys.argv) - 3:])]
ALPHA, R25, LOSS = .00393, .15, .00602                  # the deadband's part of the bus voltage beyond 2 A
T = glob.glob("/sys/bus/usb/devices/%s:1.0/text_api" % path)[0]
def text(request):
    with open(T, "w") as f: f.write(request)
    with open(T) as f: return f.read().strip("\0\n")
manager = motor.MotorManager(); manager.get_motors_by_path([path]); manager.set_auto_count()
V, OPEN = motor.ModeDesired.Velocity, motor.ModeDesired.Open
def send(mode):
    c = motor.Command(); c.mode_desired = mode; manager.write([c]); return manager.read()[0]
held = None
def hold(seconds):
    global held
    end = time.time() + seconds
    while True:
        p = send(V).motor_position
        held = p if held is None else held
        if abs((p - held + 6.2832) % 12.5664 - 6.2832) > .03: raise RuntimeError("it moves: %.3f rad" % (p - held))
        if time.time() >= end: return
        time.sleep(.004)
r, t0, rows = Recorder(text), time.time(), []
def current(seconds, samples=1000):
    """amps for that long, and the resistance over the last half of it"""
    r.start(["i_d", "v_d", "vbus"], samples, decimation=max(1, int(seconds * 50000 / samples)), lead=2500, test=("i_d", 0.0), offset=amps)
    end = time.time() + seconds + 3
    while not r.done():
        hold(.02)
        if time.time() > end: raise RuntimeError("the recorder does not end")
    d = {}
    for k, v in r.data().items(): d[k] = v
    hold(0)
    e = int(text("error"))
    if e: raise RuntimeError("error %x" % e)
    n = samples // 2; mean = {k: sum(v[-n:]) / n for k, v in d.items()}
    # the d current is spread over the phases: 4/3 of the loss of one whose current is far from 0, measured on r1 at 5 A
    resistance = (mean["v_d"] - first["loss"] * mean["vbus"]) / mean["i_d"] if first else None
    return mean, resistance
def row(what, mean, resistance):
    warmer = (resistance / first["resistance"] - 1) / (ALPHA / (1 + ALPHA * (first["temperature"] - 25)))
    t = first["temperature"] + warmer
    rows.append([what, time.time() - t0, mean["i_d"], mean["v_d"], mean["vbus"], resistance, t] + [float(text(k)) for k in ("Tmotor", "Tboard", "Tmicro", "current_limit", "iq")])
    print("%-5s %6.1f s  %.5f ohm  %5.1f C  (estimator %.1f, board %.1f, processor %.1f, limit %.1f A, iq %.2f A)" % (what, rows[-1][1], resistance, t, *rows[-1][7:]), flush=True)
    if rows[-1][8] > 90 or rows[-1][9] > 90: raise RuntimeError("the board is too hot")
    if not .6 * first["resistance"] < resistance < 1.6 * first["resistance"]: raise RuntimeError("that is no resistance")
    return t
first, why = None, "time"
try:
    while text("phase") != "3": time.sleep(.1)
    text("host_timeout=0.5"); text("probe_period=0"); hold(.5)
    # where it begins: the resistance from the estimator's probes, and what the voltage has besides it
    for _ in range(12):
        n = int(text("probes")); text("probe"); end = time.time() + 2
        while int(text("probes")) == n and time.time() < end: hold(.02)
        rows.append(["probe", time.time() - t0, float(text("resistance"))]); hold(.1)
    resistance = sum(x[2] for x in rows) / len(rows)
    mean, _ = current(.3); begin = float(text("Tboard")) if text("Tboard_ok") == "1" else 30.0
    first = dict(resistance=resistance, loss=(mean["v_d"] - resistance * mean["i_d"]) / mean["vbus"], temperature=begin)
    print("begin: %.5f ohm, %.1f C, the rest of the voltage %.5f of the bus (table %.5f)" % (resistance, begin, first["loss"], LOSS), flush=True)
    while time.time() - t0 < 60 * minutes:
        if row("heat", *current(10)) > hottest: why = "warm"; break
    t1 = time.time()
    while time.time() - t1 < 60 * cool:
        hold(5 if time.time() - t1 < 60 else 20); row("cool", *current(.3))
except RuntimeError as e: why = str(e); print("STOPPED:", e, flush=True)
finally:
    send(OPEN); text("record=0"); text("host_timeout=0.2"); text("probe_period=60")
    json.dump(dict(rows=rows, first=first, amps=amps, why=why), open(out, "w")); print("end:", why, "error", text("error"), flush=True)
