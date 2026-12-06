"""
Generates the test recordings in ../test_data/.

Each file is a made-up but physically plausible 4S Li-ion recording in the same CSV
format the app writes when you press "Start logging", so the app can replay it
(Source -> Replay file). Run:   python tools/gen_test_data.py
"""
import csv
import math
import os
import random
from datetime import datetime, timedelta

HZ = 10
DT = 1 / HZ
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "test_data")

# Protection limits used by the generator (typical NMC values; match your firmware)
OV, UV = 4.25, 2.80          # V per cell
OC_CHG, OC_DSG = 5.0, 10.0   # A, must persist for OC_DELAY
OC_DELAY = 0.5               # s
SC = 40.0                    # A, instant
OT, UT_CHG = 60.0, 0.0       # degC
CHG_OFF_MASK = 0b011110101
DSG_OFF_MASK = 0b010111010
STATE_NAMES = {0: "IDLE", 1: "CHARGING", 2: "DISCHARGING", 3: "BALANCING", 4: "FAULT"}


def ocv(s):
    s = min(max(s, 0.0), 1.0)
    return 3.0 + 1.2 * s - 0.25 * math.exp(-12 * s) + 0.05 * math.sin(3 * s)


class Pack:
    def __init__(self, soc, cap=(3.0, 2.95, 3.05, 2.9), rint=(0.042, 0.047, 0.040, 0.050),
                 temps=(23.0, 23.5, 23.2, 22.8), ambient=23.0, speed=1.0, thermal=0.25, seed=1):
        random.seed(seed)
        self.soc = list(soc)
        self.cap, self.rint = cap, rint
        self.temps = list(temps)
        self.ambient = ambient
        self.speed = speed               # how much faster than real life SOC moves
        self.thermal = thermal           # how much faster than real life temperatures move
        self.soc_mcu = sum(soc) / 4
        self.faults = 0
        self.oc_timer = 0.0
        self.t = 0.0
        self.rows = []
        self.start = datetime(2026, 11, 26, 14, 0, 0)
        self.frozen = None               # used for comms-lost
        self.temp_override = {}          # sensor index -> fixed reading

    def step(self, i_req, balance=True, extra_fault=0):
        """Advance one sample with requested current i_req (+chg / -dsg)."""
        # FETs block current in the faulted direction
        chg_ok = not (self.faults & CHG_OFF_MASK)
        dsg_ok = not (self.faults & DSG_OFF_MASK)
        i = i_req
        if i > 0 and not chg_ok:
            i = 0.0
        if i < 0 and not dsg_ok:
            i = 0.0

        # during a short the IC trips before the voltage measurement sees the full sag
        cells = [ocv(self.soc[k]) + max(i * self.rint[k], -0.6) + random.gauss(0, 0.0015) for k in range(4)]
        vmin = min(cells)
        bal = 0
        if balance and i > 0:
            for k, v in enumerate(cells):
                if v > 3.9 and v - vmin > 0.010:
                    bal |= 1 << k
        for k in range(4):
            bleed = 0.08 if bal & (1 << k) else 0.0
            self.soc[k] += (i - bleed) * DT / 3600 / self.cap[k] * self.speed
            self.soc[k] = min(max(self.soc[k], 0.0), 1.05)
        self.soc_mcu += i * 1.012 * DT / 3600 / 2.95 * self.speed
        self.soc_mcu = min(max(self.soc_mcu, 0.0), 1.0)

        # thermal: T1/T2 cells, T3 FETs+shunt (fast), T4 board (slow)
        k_s = DT * self.thermal
        for j in range(2):
            self.temps[j] += (0.0055 * (1 + 0.3 * j) * i * i - 0.004 * (self.temps[j] - self.ambient)) * k_s
        self.temps[2] += (0.045 * i * i - 0.03 * (self.temps[2] - self.ambient)) * k_s
        self.temps[3] += (0.002 * (sum(self.temps[:3]) / 3 - self.temps[3])
                          + 0.0005 * (self.ambient - self.temps[3])) * k_s
        temps = [t + random.gauss(0, 0.03) for t in self.temps]
        for idx, val in self.temp_override.items():
            temps[idx] = val

        # protection logic (what the BMS IC / firmware would do)
        f = self.faults | extra_fault
        if max(cells) > OV:
            f |= 1 << 0
        if min(cells) < UV and abs(i) <= SC:
            f |= 1 << 1
        if abs(i) > SC:
            f |= 1 << 4
        if i > OC_CHG or -i > OC_DSG:
            self.oc_timer += DT
            if self.oc_timer >= OC_DELAY:
                f |= 1 << (2 if i > 0 else 3)
        else:
            self.oc_timer = 0.0
        if max(temps) > OT:
            f |= 1 << 5
        if min(temps) < UT_CHG and i_req > 0:
            f |= 1 << 6
        self.faults = f

        if f:
            state = 4
        elif bal:
            state = 3
        elif i > 0.05:
            state = 1
        elif i < -0.05:
            state = 2
        else:
            state = 0
        soc_ic = sum(self.soc[k] * self.cap[k] for k in range(4)) / sum(self.cap) + random.gauss(0, 0.0015)

        row = dict(cells=cells, pack=sum(cells), i=i, soc_ic=min(max(soc_ic, 0), 1) * 100,
                   soc_mcu=self.soc_mcu * 100, temps=temps, state=state, faults=f, bal=bal,
                   chg=not (f & CHG_OFF_MASK), dsg=not (f & DSG_OFF_MASK))
        if self.frozen is not None:                 # comms lost: STM32 keeps last known values
            frozen = dict(self.frozen)
            frozen.update(state=4, faults=f, bal=0, chg=row["chg"], dsg=row["dsg"], i=row["i"])
            row = frozen
        self._write(row)
        self.t += DT
        return row

    def gap(self, seconds):
        """No frames for a while (cable unplugged / board reset)."""
        self.t += seconds

    def _write(self, r):
        self.rows.append([
            (self.start + timedelta(seconds=self.t)).isoformat(timespec="milliseconds"),
            f"{self.t:.2f}", *[f"{v:.4f}" for v in r["cells"]], f"{r['pack']:.3f}", f"{r['i']:.3f}",
            f"{r['soc_ic']:.2f}", f"{r['soc_mcu']:.2f}", *[f"{t:.1f}" for t in r["temps"]],
            STATE_NAMES[r["state"]], f"0x{r['faults']:04X}", r["bal"], int(r["chg"]), int(r["dsg"])])

    def save(self, name):
        os.makedirs(OUT, exist_ok=True)
        with open(os.path.join(OUT, name), "w", newline="") as fh:
            w = csv.writer(fh)
            w.writerow(["timestamp", "t_s", "cell1_V", "cell2_V", "cell3_V", "cell4_V", "pack_V", "current_A",
                        "soc_ic_pct", "soc_mcu_pct", "temp1_C", "temp2_C", "temp3_C", "temp4_C",
                        "state", "faults_hex", "balance_mask", "chg_fet", "dsg_fet"])
            w.writerows(self.rows)
        print(f"{name:34s} {len(self.rows):5d} rows  {self.t:6.1f} s")


def run(pack, seconds, current_fn, **kw):
    n = int(round(seconds * HZ))
    for _ in range(n):
        pack.step(current_fn(pack.t), **kw)


def drive_cycle(t):
    k = t % 24
    if 6 < k < 9:
        return -6.0 + 0.4 * math.sin(t * 5)
    if 15 < k < 17:
        return 1.2
    return -3.0 + 0.3 * math.sin(t * 1.7)


# ---------------------------------------------------------------- scenarios
def normal_cycle():
    p = Pack([0.300, 0.312, 0.294, 0.318], speed=15, thermal=3.75, seed=11)
    run(p, 20, lambda t: 0.0)
    i_cv = 2.0
    while True:                                   # CC then CV charge (hold max cell at ~4.18 V)
        r = p.step(i_cv)
        if max(r["cells"]) >= 4.18:
            i_cv *= 0.97
        if i_cv < 0.15:
            break
    p.soc_mcu = 1.0                               # full-charge recalibration
    run(p, 20, lambda t: 0.0)
    while min(p.soc) > 0.30:
        p.step(drive_cycle(p.t))
    run(p, 20, lambda t: 0.0)
    p.save("01_normal_cycle.csv")


def cell_overvoltage():
    # Charger fails to stop; weakest cell (cell 4) overshoots
    p = Pack([0.84, 0.86, 0.83, 0.88], speed=20, seed=12)
    run(p, 10, lambda t: 0.0)
    run(p, 80, lambda t: 2.0, balance=False)      # charger stuck on, balancing off
    run(p, 20, lambda t: 0.0)
    p.save("02_cell_overvoltage.csv")


def cell_undervoltage():
    # Drive until the weakest cell sags below UV under load
    p = Pack([0.17, 0.18, 0.17, 0.15], speed=20, seed=13)
    run(p, 10, lambda t: 0.0)
    run(p, 70, drive_cycle)
    run(p, 20, lambda t: 0.0)
    p.save("03_cell_undervoltage.csv")


def overcurrent_discharge():
    # Normal driving, then a motor stall pulls 12 A
    p = Pack([0.70, 0.71, 0.69, 0.72], seed=14)
    run(p, 30, drive_cycle)
    run(p, 3, lambda t: -12.0 + random.gauss(0, 0.3))
    run(p, 20, lambda t: -3.0)                    # load still asking; DSG FET is open
    p.save("04_overcurrent_discharge.csv")


def short_circuit():
    p = Pack([0.65, 0.66, 0.64, 0.67], seed=15)
    run(p, 25, drive_cycle)
    p.step(-85.0)                                 # one-sample spike: hardware comparator trips
    run(p, 25, lambda t: -3.0)
    p.save("05_short_circuit.csv")


def over_temperature():
    # Hard sustained discharge with poor cooling; T3 (FETs/shunt) runs away first
    p = Pack([0.90, 0.91, 0.89, 0.92], ambient=30.0, temps=(30, 30.5, 30.2, 29.8), speed=3, thermal=0.14, seed=16)
    run(p, 10, lambda t: 0.0)
    run(p, 150, lambda t: -8.5 + 0.5 * math.sin(t))
    run(p, 60, lambda t: 0.0)
    p.save("06_over_temperature.csv")


def cold_charging():
    # Pack left outside at -6 degC, someone plugs the charger in
    p = Pack([0.40, 0.41, 0.39, 0.42], ambient=-6.0, temps=(-5.8, -5.6, -5.9, -6.2), seed=17)
    run(p, 15, lambda t: 0.0)
    run(p, 30, lambda t: 1.5)                     # charge request blocked by UT
    run(p, 30, lambda t: -2.0)                    # discharge still allowed
    p.save("07_cold_charging.csv")


def cell_imbalance():
    # Badly matched pack: 150 mV spread, passive balancing slowly closes it at top of charge
    p = Pack([0.78, 0.84, 0.76, 0.86], speed=12, seed=18)
    run(p, 10, lambda t: 0.0)
    run(p, 85, lambda t: 1.0)
    run(p, 10, lambda t: 0.0)
    p.save("08_cell_imbalance.csv")


def thermistor_disconnected():
    # T2's connector falls off mid-drive: open NTC reads -40 degC
    p = Pack([0.60, 0.61, 0.59, 0.62], seed=19)
    run(p, 25, drive_cycle)
    p.temp_override[1] = -40.0
    run(p, 10, drive_cycle)
    run(p, 20, lambda t: 1.0)                     # attempt to charge -> under-temperature fault
    p.save("09_thermistor_disconnected.csv")


def bms_ic_comms_lost():
    # STM32 loses the BMS IC: readings freeze, STM32 opens both FETs
    p = Pack([0.55, 0.56, 0.54, 0.57], seed=20)
    run(p, 25, drive_cycle)
    last = p.step(drive_cycle(p.t))
    p.frozen = last
    run(p, 25, drive_cycle, extra_fault=1 << 7)
    p.save("10_bms_ic_comms_lost.csv")


def link_dropout():
    # Normal data, then the CAN cable is unplugged for 5 s, then reconnected
    p = Pack([0.50, 0.51, 0.49, 0.52], seed=21)
    run(p, 20, drive_cycle)
    p.gap(5.0)
    run(p, 20, drive_cycle)
    p.save("11_link_dropout.csv")


if __name__ == "__main__":
    for fn in (normal_cycle, cell_overvoltage, cell_undervoltage, overcurrent_discharge, short_circuit,
               over_temperature, cold_charging, cell_imbalance, thermistor_disconnected,
               bms_ic_comms_lost, link_dropout):
        fn()
