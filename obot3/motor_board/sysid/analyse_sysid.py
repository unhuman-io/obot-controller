"""The motor out of the recordings of measure_sysid.py: analyse_sysid.py <in.npz> [plot.png]

The firmware's i_d, i_q are peaks of the phase currents, and its v_d, v_q 3/2 of the peaks of
the phase voltages: their products are the power, so the volts per rad/s are the Nm per A."""
import sys
import numpy as np
from scipy import optimize, signal

FS = 50000.0


def position(data, name, cpr):
    """rad, without the wraps at +-1 turn"""
    return np.unwrap(data[name + "/encoder"].astype(float), period=2 * cpr) * 2 * np.pi / cpr


def response(e, u, y, fs, n):
    """y over u at the frequencies, from what the test signal e has to do with each. And the coherence with e"""
    k = dict(fs=fs, nperseg=n, noverlap=n // 2)
    f, eu = signal.csd(e, u, **k)
    _, ey = signal.csd(e, y, **k)
    _, c = signal.coherence(e, y, **k)
    return f[1:], (ey / eu)[1:], c[1:]


def electrical(data, axis, ifilter_hz=20000.0):
    v = "v" + axis[1:]
    runs = sorted({k.rsplit("/", 1)[0] for k in data if k.startswith("current/" + axis)})
    r = [response(data[n + "/excitation"].astype(float), data[n + "/" + v].astype(float), data[n + "/" + axis].astype(float), FS, 1024) for n in runs]
    f, h, c = r[0][0], np.mean([x[1] for x in r], 0), np.mean([x[2] for x in r], 0)
    z = np.exp(2j * np.pi * f / FS)
    x = 2 * np.pi * ifilter_hz / FS
    alpha = x / (x + 1)
    h = h / (alpha / (1 - (1 - alpha) / z))         # without the current filter

    def model(p):
        resistance, inductance, delay = np.exp(p[0]), np.exp(p[1]), p[2]
        a = np.exp(-resistance / FS / inductance)
        return (1 - a) / resistance / (1 - a / z) * z ** -delay

    use = (f < 15000) & (c > .5)
    w = 1 / np.sqrt(f[use])
    cost = lambda p: np.concatenate([(w * np.log(np.abs(model(p)[use] / h[use]))), w * np.angle(model(p)[use] / h[use])])
    best = min((optimize.least_squares(cost, [np.log(r0), np.log(l0), 1.5], loss="soft_l1", f_scale=.02) for r0 in (.2, 1, 4) for l0 in (1e-4, 1e-3, 5e-3)), key=lambda s: s.cost)
    return dict(R=np.exp(best.x[0]), L=np.exp(best.x[1]), delay=best.x[2], f=f, h=h, model=model(best.x), coherence=c, used=int(use.sum()))


def speeds(data, cpr):
    rows = []
    for name in sorted({k.rsplit("/", 1)[0] for k in data if k.startswith("kt/")}, key=lambda n: float(n[3:])):
        p = position(data, name, cpr)
        fs = FS / 32
        w = np.polyfit(np.arange(len(p)) / fs, p, 1)[0]
        rows.append((w, *(float(np.mean(data[name + "/" + s])) for s in ("i_q", "v_q", "i_d", "v_d"))))
    t = np.array(rows)
    w, i, v = t[:, 0], t[:, 1], t[:, 2]
    sign = np.sign(np.sum(w * v))                   # of the encoder against the motor
    w = sign * w
    (kt, r, offset), res, *_ = np.linalg.lstsq(np.c_[w, i, np.ones_like(w)], v, rcond=None)
    (kt2, side), *_ = np.linalg.lstsq(np.c_[w, np.sign(w)], v, rcond=None)     # everything that has only the direction in one
    (viscous, coulomb, bias), *_ = np.linalg.lstsq(np.c_[w, np.sign(w), np.ones_like(w)], i, rcond=None)
    return dict(table=np.c_[w, t[:, 1:]], Kt=kt2, side=side, Kt_with_R=kt, R_with=r, viscous=viscous, coulomb=coulomb, bias=bias, sign=sign)


def mechanical(data, name, decimation, cpr, sign):
    e, i = data[name + "/excitation"].astype(float), data[name + "/i_q"].astype(float)
    p = sign * position(data, name, cpr)
    fs = FS / decimation
    p = signal.detrend(p)
    f, h, c = response(e, i, p, fs, 1024)
    return dict(f=f, h=h, coherence=c, kt_over_j=np.abs(h) * (2 * np.pi * f) ** 2)


def coast(data, cpr):
    """rad/s^2 that friction takes: constant and per rad/s, from the position while it slows down by itself"""
    out = []
    for name in sorted({k.rsplit("/", 1)[0] for k in data if k.startswith("coast/")}):
        p, fs = np.abs(position(data, name, cpr) - position(data, name, cpr)[0]), 1000.0
        w = signal.savgol_filter(p, 31, 2, deriv=1, delta=1 / fs)
        begin, end = np.argmax(w < .93 * w[20]), np.argmax(w < .5)
        if end - begin < 50:
            continue
        t = np.arange(end - begin) / fs
        c = np.polyfit(w[begin:end], np.gradient(w, 1 / fs)[begin:end], 1)
        # the position is the cleaner signal: w' = -a - b w integrated twice
        def model(q):
            return q[3] + (q[0] + q[1] / q[2]) * (1 - np.exp(-q[2] * t)) / q[2] - q[1] / q[2] * t
        q = optimize.least_squares(lambda q: model(q) - p[begin:end], [w[begin], max(-c[1], .1), max(-c[0], .01), p[begin]], bounds=([0, 0, 1e-4, -1e3], [50, 500, 50, 1e3]), x_scale=[5, 10, .5, 1]).x
        out.append((q[1], q[2], end / fs))
    return out


def analyse(data):
    cpr = int(data["cpr"])
    out = {}
    for axis in ("i_d", "i_q"):
        if any(k.startswith("current/" + axis) for k in data):
            out[axis] = electrical(data, axis)
    if any(k.startswith("kt/") for k in data):
        out["speeds"] = speeds(data, cpr)
    sign = out["speeds"]["sign"] if "speeds" in out else 1
    for v in (0, 2):
        for kind, decimation in (("slow", 50), ("fast", 5)):
            name = "mech/%s%d" % (kind, v)
            if name + "/i_q" in data:
                out[name] = mechanical(data, name, decimation, cpr, sign)
    if any(k.startswith("coast/") for k in data):
        out["coast"] = coast(data, cpr)
    return out


def report(out):
    for axis in ("i_d", "i_q"):
        if axis in out:
            o = out[axis]
            print("%s: R %.3f ohm, L %.3f mH in the firmware's volts (phase: %.3f ohm, %.3f mH), delay %.2f periods, fit over %d frequencies" %
                  (axis, o["R"], 1e3 * o["L"], o["R"] * 2 / 3, o["L"] * 2e3 / 3, o["delay"], o["used"]))
            for f in (100, 500, 1000, 2000, 5000, 10000):
                n = np.argmin(abs(o["f"] - f))
                print("   %6.0f Hz  %.4f A/V %6.1f deg, model %.4f %6.1f, coherence %.2f" % (o["f"][n], abs(o["h"][n]), np.degrees(np.angle(o["h"][n])), abs(o["model"][n]), np.degrees(np.angle(o["model"][n])), o["coherence"][n]))
    if "speeds" in out:
        s = out["speeds"]
        print("Kt %.4f Nm/A (%.4f with the resistance %.2f ohm in the fit)" % (s["Kt"], s["Kt_with_R"], s["R_with"]))
        print("friction: %.4f A + %.4f A per rad/s = %.4f Nm + %.4f Nm per rad/s, offset %.4f A" % (s["coulomb"], s["viscous"], s["coulomb"] * s["Kt"], s["viscous"] * s["Kt"], s["bias"]))
        for row in s["table"]:
            print("   %7.3f rad/s  iq %7.4f  vq %7.4f  id %7.4f  vd %7.4f" % tuple(row))
    for name in [k for k in out if k.startswith("mech")]:
        o = out[name]
        print(name + ": Kt/J by frequency: " + "  ".join("%.0f Hz %.2f (%.2f)" % (o["f"][n], o["kt_over_j"][n], o["coherence"][n]) for n in [np.argmin(abs(o["f"] - f)) for f in (4, 8, 15, 30, 50, 80, 120, 200, 400, 800) if f < o["f"][-1]]))
    for a, b, t in out.get("coast", []):
        print("coast: %.3f + %.3f w rad/s^2, stands after %.1f s" % (a, b, t))


if __name__ == "__main__":
    data = dict(np.load(sys.argv[1]))
    report(analyse(data))
