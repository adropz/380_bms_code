"""
Data sources.

* CanSource emits raw CAN frames (id, bytes); the GUI decodes them with protocol.py,
  which matches the team firmware (can_bms.c).
* SimSource and ReplaySource emit complete readings (dicts) once per cycle. They are not
  limited by the firmware's two-frame format, so they also carry SOC and four temperatures.
"""
import math
import random
import time

from PySide6.QtCore import QThread, Signal

import protocol as P


class CanSource(QThread):
    """Reads frames from a real CAN adapter via python-can."""
    frame = Signal(int, bytes)
    error = Signal(str)

    def __init__(self, interface, channel, bitrate):
        super().__init__()
        self.interface, self.channel, self.bitrate = interface, channel, bitrate
        self._running = False
        self.bus = None

    def run(self):
        try:
            from canutil import open_bus
            self.bus = open_bus(self.interface, self.channel, self.bitrate)
        except Exception as e:  # noqa: BLE001 - show any adapter error to the user
            self.error.emit(f"Could not open CAN bus: {e}")
            return
        self._running = True
        while self._running:
            try:
                msg = self.bus.recv(timeout=0.2)
            except Exception as e:  # noqa: BLE001
                self.error.emit(f"CAN read error: {e}")
                break
            if msg is not None and not msg.is_error_frame:
                self.frame.emit(msg.arbitration_id, bytes(msg.data))
        try:
            self.bus.shutdown()
        except Exception:  # noqa: BLE001
            pass

    def send(self, arbitration_id, data):
        if self.bus is None:
            return
        import can
        try:
            self.bus.send(can.Message(arbitration_id=arbitration_id, data=data,
                                      is_extended_id=False))
        except Exception as e:  # noqa: BLE001
            self.error.emit(f"CAN send error: {e}")

    def stop(self):
        self._running = False
        self.wait(1000)


class SimSource(QThread):
    """Fake 4S Li-ion pack: cycles charge/discharge, slight cell imbalance,
    passive balancing at the top of charge. Responds to GUI commands."""
    data = Signal(dict)
    error = Signal(str)

    CAPACITY_AH = 3.0
    RATE_HZ = 10

    def __init__(self):
        super().__init__()
        self._running = False
        self.soc = [0.55, 0.57, 0.54, 0.58]
        self.soc_mcu = sum(self.soc) / 4
        self.temps = [24.0, 25.0, 24.5, 23.0]   # T1 cells 1-2, T2 cells 3-4, T3 FETs/shunt, T4 board
        self.balance_enabled = True
        self.faults = 0
        self.hb = 0
        self.t0 = time.time()

    @staticmethod
    def ocv(soc):
        # Rough NMC open-circuit-voltage curve
        soc = min(max(soc, 0.0), 1.0)
        return 3.0 + 1.2 * soc - 0.25 * math.exp(-12 * soc) + 0.05 * math.sin(3 * soc)

    def run(self):
        self._running = True
        dt = 1.0 / self.RATE_HZ
        r_int = 0.045
        while self._running:
            t = time.time() - self.t0
            # 120 s period: charge at +1.5 A, then discharge at -2.5 A with ripple
            phase = (t % 120) / 120
            if phase < 0.5:
                current, state = 1.5, 1
            else:
                current, state = -2.5 + 0.4 * math.sin(t * 2.0), 2
            if self.faults:
                current = 0.0   # FETs open

            cells = []
            bal_mask = 0
            for i in range(4):
                v = self.ocv(self.soc[i]) + current * r_int + random.gauss(0, 0.002)
                cells.append(v)
            vmin = min(cells)
            for i, v in enumerate(cells):
                if self.balance_enabled and state == 1 and v - vmin > 0.010 and v > 3.9:
                    bal_mask |= 1 << i
            if bal_mask and state == 1:
                state = 3

            for i in range(4):
                bleed = 0.08 if bal_mask & (1 << i) else 0.0   # ~80 mA bleed
                # sped up x40 so the demo moves visibly
                self.soc[i] += (current - bleed) * dt / 3600 / self.CAPACITY_AH * 40
                self.soc[i] = min(max(self.soc[i], 0.0), 1.0)
            self.soc_mcu += current * dt / 3600 / self.CAPACITY_AH * 40
            self.soc_mcu = min(max(self.soc_mcu, 0.0), 1.0)
            soc_ic = sum(self.soc) / 4 + random.gauss(0, 0.002)

            heat = 0.02 * current ** 2
            for i in (0, 1):
                self.temps[i] += (heat - 0.01 * (self.temps[i] - 24.0)) * dt + random.gauss(0, 0.02)
            self.temps[2] += (2.5 * heat - 0.05 * (self.temps[2] - 24.0)) * dt + random.gauss(0, 0.02)
            self.temps[3] += 0.01 * (sum(self.temps[:3]) / 3 - self.temps[3]) * dt + random.gauss(0, 0.01)

            faults = self.faults
            if max(cells) > 4.25:
                faults |= 1 << 0
            if min(cells) < 2.8:
                faults |= 1 << 1
            if max(t for t in self.temps if t is not None) > 60:
                faults |= 1 << 5
            self.faults = faults
            chg = not (faults & P.CHG_OFF_MASK)
            dsg = not (faults & P.DSG_OFF_MASK)
            if faults:
                state = 4

            self.data.emit({
                "cell_v": cells, "pack_v": sum(cells), "current_a": current,
                "soc_ic": soc_ic * 100, "soc_mcu": self.soc_mcu * 100,
                "temps_c": list(self.temps), "faults": faults, "balance_mask": bal_mask,
                "state": P.STATES[state], "chg_fet": chg, "dsg_fet": dsg, "heartbeat": self.hb,
            })
            self.hb = (self.hb + 1) & 0xFF
            time.sleep(dt)

    def send(self, arbitration_id, data):
        if arbitration_id != P.ID_CMD:
            return
        cmd, arg = data[0], data[1]
        if cmd == P.COMMANDS["clear_faults"]:
            self.faults = 0
        elif cmd == P.COMMANDS["balancing_enable"]:
            self.balance_enabled = bool(arg)
        elif cmd == P.COMMANDS["reset_soc"]:
            self.soc_mcu = arg / 100.0

    def inject_fault(self, bit):
        self.faults |= 1 << bit

    def stop(self):
        self._running = False
        self.wait(1000)


class ReplaySource(QThread):
    """Plays back a CSV recording (the app's own log format, or the files in test_data/)
    as if it were arriving live over CAN. Gaps in t_s are kept, so a dropout in the
    recording shows up as a lost heartbeat."""
    data = Signal(dict)
    error = Signal(str)
    progress = Signal(float, float)   # position s, length s

    def __init__(self, path, speed=1.0, loop=True):
        super().__init__()
        self.path, self.speed, self.loop = path, speed, loop
        self._running = False
        self.rows = []

    def load(self):
        import csv
        with open(self.path, newline="") as fh:
            reader = csv.DictReader(fh)
            need = {"t_s", "cell1_V", "cell2_V", "cell3_V", "cell4_V", "current_A"}
            missing = need - set(reader.fieldnames or [])
            if missing:
                raise ValueError(f"not a BMS log: missing columns {', '.join(sorted(missing))}")
            for r in reader:
                def num(key, default=None):
                    v = r.get(key, "")
                    return default if v in ("", None) else float(v)
                cells = [num(f"cell{i}_V") for i in range(1, 5)]
                self.rows.append({
                    "t": num("t_s"),
                    "cells": cells,
                    "pack": num("pack_V", sum(cells)),
                    "i": num("current_A"),
                    "soc_ic": num("soc_ic_pct"),
                    "soc_mcu": num("soc_mcu_pct"),
                    "temps": [num(f"temp{i}_C") for i in range(1, 5)],
                    "state": r.get("state") or "IDLE",
                    "faults": int(r.get("faults_hex") or "0", 16),
                    "bal": int(float(r.get("balance_mask") or 0)),
                    "chg": bool(int(float(r.get("chg_fet") or 1))),
                    "dsg": bool(int(float(r.get("dsg_fet") or 1))),
                })
        if not self.rows:
            raise ValueError("file has no data rows")

    def run(self):
        try:
            self.load()
        except Exception as e:  # noqa: BLE001
            self.error.emit(f"Could not open replay file: {e}")
            return
        self._running = True
        t0, t_end = self.rows[0]["t"], self.rows[-1]["t"]
        hb = 0
        while self._running:
            prev_t = None
            for r in self.rows:
                if not self._running:
                    break
                if prev_t is not None:
                    dt = r["t"] - prev_t
                    # gaps (no data for >1 s) play in real time so a dropout is always visible
                    wait = dt if dt > 1.0 else dt / max(self.speed, 0.01)
                    end = time.time() + wait
                    while self._running and time.time() < end:   # stay responsive during gaps
                        time.sleep(min(0.05, max(0.0, end - time.time())))
                prev_t = r["t"]
                self.data.emit({
                    "cell_v": r["cells"], "pack_v": r["pack"], "current_a": r["i"],
                    "soc_ic": r["soc_ic"], "soc_mcu": r["soc_mcu"], "temps_c": r["temps"],
                    "faults": r["faults"], "balance_mask": r["bal"], "state": r["state"],
                    "chg_fet": r["chg"], "dsg_fet": r["dsg"], "heartbeat": hb})
                hb = (hb + 1) & 0xFF
                self.progress.emit(r["t"] - t0, t_end - t0)
            if not self.loop:
                break

    def send(self, arbitration_id, data):
        self.error.emit("Replaying a recording: commands to the BMS are ignored")

    def stop(self):
        self._running = False
        self.wait(1000)
