"""
CAN protocol between the STM32G474 BMS firmware (can_bms.c) and this GUI.

Matches the team firmware exactly as it is (can_bms.c, 2026-11-24). If the firmware's
frames change, this file is the only place in the GUI to update.

Standard 11-bit IDs, little-endian, 8 data bytes, sent every BMS_LOOP_PERIOD_MS (200 ms):

ID     Bytes  Contents (from BQ76952_Data_t)
0x100  0-7    cell 1..4 voltage, uint16 each, mV                  (cell_mv[4])
0x101  0-1    stack voltage, uint16, 10 mV                        (stack_10mv)
       2-3    pack current, int16, mA, + = charge, - = discharge  (current_ma)
       4      BQ76952 FET_Status register 0x7F (raw)              (fet_status)
                bit0 = CHG FET on, bit2 = DSG FET on
       5      BQ76952 Safety_Status_A register 0x03 (raw)         (safety_status_a)
                bit2 CUV, bit3 COV, bit4 OCC, bit5 OCD1, bit6 OCD2, bit7 SCD
       6      balancing mask, bit n = cell n+1                    (bal_mask)
       7      BQ76952 die temperature, int8, whole degC           (temp_c)
0x102  0-1    hybrid SOC, uint16, 0.1 %                           (soc_ic_deci_pct)
       2-3    MCU coulomb-count SOC, uint16, 0.1 %                (soc_mcu_deci_pct)
       4-6    TS1, TS2, TS3 thermistor temperature, int8, degC    (ext_temp_c[0..2])
       7      flags: bit0 SOC valid, bit1 OCV sync active,
                     bit2..4 TS1..TS3 reading valid
              Values whose flag is clear are shown as "n/a".

Frames arrive in the order 0x100, 0x101, 0x102. The last one of the cycle is the
heartbeat: 0x102 on current firmware, 0x101 on older firmware that has no 0x102.
TS1..TS3 are shown as T2..T4 (between cells 1-2, 2-3, 3-4); T1 is the BQ76952 die.
The firmware does not accept commands (RX frames are rejected).
"""
import struct

ID_CELLS = 0x100
ID_PACK = 0x101
ID_SOC_TEMPS = 0x102
ID_CMD = 0x200                # reserved for future PC -> BMS commands

NUM_CELLS = 4
NUM_TEMPS = 4

# BQ76952 register bits (bq76952.h)
BQ_FET_CHG = 1 << 0
BQ_FET_DSG = 1 << 2
BQ_CUV, BQ_COV, BQ_OCC, BQ_OCD1, BQ_OCD2, BQ_SCD = (1 << 2), (1 << 3), (1 << 4), (1 << 5), (1 << 6), (1 << 7)

# GUI fault bits (shown as lamps / pop-ups / fault guide)
FAULT_BITS = {
    0: "Cell over-voltage",
    1: "Cell under-voltage",
    2: "Over-current (charge)",
    3: "Over-current (discharge)",
    4: "Short circuit",
    5: "Over-temperature",
    6: "Under-temperature",
    7: "BMS IC comms lost",
    8: "MCU watchdog reset",
}

STATES = {0: "IDLE", 1: "CHARGING", 2: "DISCHARGING", 3: "BALANCING", 4: "FAULT"}
CURRENT_DEADBAND_A = 0.05      # |I| below this counts as idle

COMMANDS = {
    "clear_faults": 0x01,
    "balancing_enable": 0x02,   # arg: 0 = off, 1 = on
    "reset_soc": 0x03,          # arg: SOC in %, 0..100
}
FIRMWARE_ACCEPTS_COMMANDS = False   # can_bms.c rejects all RX frames for now


def faults_from_safety_a(ssa):
    """BQ76952 Safety_Status_A -> GUI fault bits."""
    f = 0
    if ssa & BQ_COV:
        f |= 1 << 0
    if ssa & BQ_CUV:
        f |= 1 << 1
    if ssa & BQ_OCC:
        f |= 1 << 2
    if ssa & (BQ_OCD1 | BQ_OCD2):
        f |= 1 << 3
    if ssa & BQ_SCD:
        f |= 1 << 4
    return f


def state_name(faults, bal_mask, current_a):
    if faults:
        return "FAULT"
    if bal_mask:
        return "BALANCING"
    if current_a > CURRENT_DEADBAND_A:
        return "CHARGING"
    if current_a < -CURRENT_DEADBAND_A:
        return "DISCHARGING"
    return "IDLE"


def decode(arbitration_id, data):
    """Return a dict of decoded fields, or None for IDs this GUI doesn't use."""
    data = bytes(data).ljust(8, b"\x00")
    if arbitration_id == ID_CELLS:
        mv = struct.unpack_from("<4H", data)
        return {"cell_v": [v / 1000.0 for v in mv]}
    if arbitration_id == ID_PACK:
        stack_10mv, current_ma, fet, ssa, bal, temp_c = struct.unpack_from("<HhBBBb", data)
        current_a = current_ma / 1000.0
        faults = faults_from_safety_a(ssa)
        bal &= 0x0F
        return {
            "pack_v": stack_10mv / 100.0,
            "current_a": current_a,
            "temp_die": float(temp_c),           # merged into temps_c[0] by the GUI
            "faults": faults,
            "balance_mask": bal,
            "state": state_name(faults, bal, current_a),
            "chg_fet": bool(fet & BQ_FET_CHG),
            "dsg_fet": bool(fet & BQ_FET_DSG),
            "fet_raw": fet,
            "safety_raw": ssa,
        }
    if arbitration_id == ID_SOC_TEMPS:
        soc_ic, soc_mcu, t1, t2, t3, flags = struct.unpack_from("<HHbbbB", data)
        soc_ok = bool(flags & 0x01)
        ext = [float(t) if flags & (1 << (2 + i)) else None for i, t in enumerate((t1, t2, t3))]
        return {
            "soc_ic": soc_ic / 10.0 if soc_ok and soc_ic != 0xFFFF else None,
            "soc_mcu": soc_mcu / 10.0 if soc_ok and soc_mcu != 0xFFFF else None,
            "temp_ext": ext,                     # merged into temps_c[1..3] by the GUI
            "ocv_sync": bool(flags & 0x02),
        }
    return None


# ---- encoders: build frames in the firmware's layout (tests, virtual bus) ----

def encode_cells(cell_v):
    return struct.pack("<4H", *[int(round(v * 1000)) for v in cell_v])


def encode_pack_status(pack_v, current_a, chg_fet=True, dsg_fet=True, safety_raw=0, bal_mask=0, temp_c=25):
    fet = (BQ_FET_CHG if chg_fet else 0) | (BQ_FET_DSG if dsg_fet else 0)
    return struct.pack("<HhBBBb", int(round(pack_v * 100)), int(round(current_a * 1000)),
                       fet, safety_raw & 0xFF, bal_mask & 0xFF, int(round(temp_c)))


def encode_soc_temps(soc_ic=None, soc_mcu=None, ext_temps=(None, None, None), ocv_sync=False,
                     invalid_soc=0xFFFF, invalid_temp=-128):
    flags = 0
    if soc_ic is not None and soc_mcu is not None:
        flags |= 1
        if ocv_sync:
            flags |= 2
    raw_t = []
    for i, t in enumerate(ext_temps):
        if t is None:
            raw_t.append(invalid_temp)
        else:
            flags |= 1 << (2 + i)
            raw_t.append(int(round(t)))
    si = int(round(soc_ic * 10)) if flags & 1 else invalid_soc
    sm = int(round(soc_mcu * 10)) if flags & 1 else invalid_soc
    return struct.pack("<HHbbbB", si, sm, *raw_t, flags)


def encode_command(name, arg=0):
    return bytes([COMMANDS[name], arg & 0xFF, 0, 0, 0, 0, 0, 0])


# Which FET each fault opens. The real board reports its FET state itself (FET_Status in 0x101);
# these masks are what the simulator assumes and what the fault guide describes.
# Match them to your firmware.
CHG_OFF_MASK = 0b011110101   # OV, OC-chg, SC, OT, UT, comms lost
DSG_OFF_MASK = 0b010111010   # UV, OC-dsg, SC, OT, comms lost

# Plain-language descriptions used by the Fault guide page and the pop-up.
# Threshold values are typical for NMC/NCA 18650/21700 cells; use the ones from your
# cell datasheet and BMS IC configuration.
FAULT_INFO = {
    0: {"short": "A cell is above its maximum safe voltage.",
        "meaning": "At least one cell has gone above the over-voltage limit (typically 4.20–4.25 V per cell). "
                   "Overcharging breaks down the electrolyte and plates lithium, which causes heating, gassing and, "
                   "in the worst case, thermal runaway.",
        "causes": "Charger voltage set too high or not stopping; one cell filling before the others because the "
                  "pack is unbalanced; balancing not working; a sense wire reading high.",
        "action": "Charge FET opens. Discharge is still allowed so the cell can come back down.",
        "todo": "Stop charging. Check the charger setting and the cell spread (Δ). Once the cell is back below the "
                "release voltage, the BMS clears the fault itself."},
    1: {"short": "A cell is below its minimum safe voltage.",
        "meaning": "At least one cell has dropped below the under-voltage limit (typically 2.8–3.0 V). Deep discharge "
                   "dissolves the copper current collector and permanently loses capacity. A cell left far below "
                   "~2 V may be unsafe to recharge.",
        "causes": "Pack run flat; a weak or high-resistance cell sagging under load; long storage (self-discharge); "
                  "a sense wire reading low.",
        "action": "Discharge FET opens. Charging is still allowed.",
        "todo": "Remove the load and recharge slowly. If the same cell is always lowest, it may be weak. Check its "
                "capacity and connections."},
    2: {"short": "Charge current is above the limit.",
        "meaning": "More current is flowing into the pack than the charge limit allows, for longer than the "
                   "delay time. Charging too fast heats the cells and plates lithium, especially when cold.",
        "causes": "Charger current set too high; wrong charger; strong regenerative braking.",
        "action": "Charge FET opens.",
        "todo": "Reduce the charger current. The BMS clears the fault after its recovery delay."},
    3: {"short": "Discharge current is above the limit.",
        "meaning": "The load is drawing more current than the discharge limit allows, for longer than the delay "
                   "time. Sustained over-current overheats the cells, FETs, shunt and wiring.",
        "causes": "Load too large; motor stall; large inrush into capacitors at switch-on.",
        "action": "Discharge FET opens.",
        "todo": "Reduce or disconnect the load. The BMS clears the fault after its recovery delay."},
    4: {"short": "A very large current was detected: likely a short circuit.",
        "meaning": "The BMS IC's fast hardware comparator saw a current far above normal across the shunt and "
                   "switched off within microseconds, before the firmware could react.",
        "causes": "Output terminals shorted; a wiring fault; a failed component on the load side.",
        "action": "Both FETs open within microseconds.",
        "todo": "Find and remove the short before re-energising the output. Inspect the FETs, fuse, shunt and "
                "wiring for damage first."},
    5: {"short": "A temperature sensor is above the safe limit.",
        "meaning": "A sensor is above the over-temperature limit (typically ~45 °C for charging, ~60 °C for "
                   "discharging). Heat speeds up cell ageing and, past a point, can lead to thermal runaway.",
        "causes": "High current; poor cooling or a hot environment; a loose, high-resistance connection making a "
                  "hot spot; a failing cell.",
        "action": "Both FETs open.",
        "todo": "Let the pack cool below the release temperature. Check which sensor tripped. A hot T3 points "
                "to the FETs or shunt, a hot T1/T2 to the cells."},
    6: {"short": "A temperature sensor is below the safe limit.",
        "meaning": "A sensor is below the under-temperature limit (typically 0 °C for charging). Charging lithium "
                   "cells in the cold plates metallic lithium on the anode, which permanently damages them.",
        "causes": "Cold environment, or a disconnected thermistor. An open NTC reads as extremely cold "
                  "(e.g. −40 °C).",
        "action": "Charge FET opens. Discharge is still allowed, with reduced performance.",
        "todo": "Warm the pack before charging. If the reading is unrealistically low, check the thermistor "
                "connection."},
    7: {"short": "The STM32 cannot talk to the BMS IC.",
        "meaning": "The STM32 has lost communication with the battery-monitor IC, so it can no longer see cell "
                   "voltages, current or temperatures. The IC's own hardware protection still works.",
        "causes": "Loose wiring or connector; the IC in shutdown or resetting; bus noise; missing pull-ups.",
        "action": "The STM32 opens both FETs as a precaution.",
        "todo": "Check the IC's power and the communication lines, then power-cycle the board."},
    8: {"short": "The STM32 froze and was restarted by its watchdog.",
        "meaning": "The firmware stopped responding, so the watchdog timer reset the STM32. Protection carried on "
                   "in the BMS IC during the reset (requirement P2).",
        "causes": "A firmware hang or infinite loop; stack overflow; supply brown-out.",
        "action": "No FET change from this flag. It is a record that a reset happened.",
        "todo": "Investigate the firmware (debugger, logs)."},
}

