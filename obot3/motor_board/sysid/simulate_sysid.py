"""analyse_sysid.py on a motor whose values are known: the fast loop as in the firmware, with noise."""
import numpy as np
from analyse_sysid import analyse, report

R, L, KT, J, TC, B = 0.9, 1.1e-3, 1.2, 0.045, 0.12, 0.01      # of a phase, KT 3/2 of its back emf
DT, CPR = 1 / 50000.0, 1 << 24
rng = np.random.default_rng(1)


class Sim:
    def __init__(self):
        self.i, self.w, self.p, self.integral, self.filtered = np.zeros(2), 0.0, 1.0, np.zeros(2), np.zeros(2)
        self.v = np.zeros(2); self.vi = 0.0; self.wf = 0.0; self.iout = 0.0; self.k = 0; self.lfsr = 1; self.left = 0; self.bit = 0; self.command = 0.0
        self.alpha = 2 * np.pi * 20000 * DT / (2 * np.pi * 20000 * DT + 1)

    def prbs(self, hold):
        if self.left == 0:
            self.left = hold; b = (self.lfsr >> 14 ^ self.lfsr >> 13) & 1; self.lfsr = (self.lfsr << 1 | b) & 0x7fff; self.bit = b
        self.left -= 1
        return 1.0 if self.bit else -1.0

    def run(self, steps, w_desired, axis=None, amplitude=0, hold=1, decimation=1, on=True):
        a = np.exp(-R * DT / L); rows = []
        for n in range(steps):
            meas = self.i + rng.normal(0, .08, 2); self.filtered += self.alpha * (meas - self.filtered)
            enc = int(self.p / (2 * np.pi) * CPR + rng.normal(0, 40))
            enc = (enc + CPR) % (2 * CPR) - CPR
            if self.k % 5 == 0:
                err = w_desired - self.w; self.vi = np.clip(self.vi + 200 * 1e-4 * err, -4, 4); self.command = np.clip(4 * err + self.vi, -5, 5)
            self.k += 1
            e = amplitude * self.prbs(hold) if axis else 0.0
            want = np.array([e if axis == "i_d" else 0.0, self.command + (e if axis == "i_q" else 0.0)]) if on else np.zeros(2)
            err = want - self.filtered; self.integral = np.clip(self.integral + .1 * err, -8, 8)
            v = np.clip(2.5 * err + self.integral, -10, 10) if on else np.array([0, KT / 1.5 * self.w])
            if n % decimation == 0: rows.append((e, self.filtered[0], self.filtered[1], v[0], v[1], want[1], enc))
            # v is on the motor from 3/4 of a period later on: the pwm's update after the sampling
            for part, u in ((.25, self.v), (.75, v)):
                a1 = np.exp(-R * DT * part / L); back = np.array([0, KT / 1.5 * self.w])
                self.i = a1 * self.i + (1 - a1) / R * (u - back)
            if not on: self.i[:] = 0
            self.v = v
            torque = KT * self.i[1] - TC * np.tanh(self.w / .02) - B * self.w
            self.w += DT * torque / J; self.p += DT * self.w
        return np.array(rows)


data = {"cpr": np.array(CPR), "phase_volts": np.array(1)}
def take(name, steps, w, names, **k):
    s = Sim(); s.w = w; s.vi = (TC * np.sign(w) + B * w) / KT; s.integral = np.array([0, KT / 1.5 * w])
    s.run(3000, w, k.get("axis"), k.get("amplitude", 0), k.get("hold", 1))
    rows = s.run(steps, w, **k)
    col = dict(excitation=0, i_d=1, i_q=2, v_d=3, v_q=4, i_q_desired=5, encoder=6)
    for n in names: data["%s/%s" % (name, n)] = rows[:, col[n]]
for axis, v in (("i_d", "v_d"), ("i_q", "v_q")):
    for k in range(2): take("current/%s%d" % (axis, k), 4096, 0, ["excitation", axis, v], axis=axis, amplitude=1.0)
for w in (-6, -3, -1.5, 1.5, 3, 6): take("kt/%g" % w, 320 * 32, w, ["i_d", "i_q", "v_d", "v_q", "encoder"], decimation=32)
take("mech/slow2", 4096 * 50, 2, ["excitation", "i_q", "encoder"], decimation=50, axis="i_q", amplitude=1.0, hold=250)
take("mech/fast2", 4096 * 5, 2, ["excitation", "i_q", "encoder"], decimation=5, axis="i_q", amplitude=2.0, hold=10)
t = np.arange(8000) / 1000.0; w = np.maximum((6 + TC / B) * np.exp(-B / J * t) - TC / B, 0)
data["coast/6/encoder"] = (np.cumsum(w) / 1000 / (2 * np.pi) * CPR + CPR) % (2 * CPR) - CPR
out = analyse(data); report(out)
print("true: R %.3f L %.3f mH, delay 0.75 + 1 sample, Kt %.3f, Kt/J %.2f, friction %.4f Nm %.4f, coast %.3f %.3f" % (R, L * 1e3, KT, KT / J, TC, B, TC / J, B / J))
