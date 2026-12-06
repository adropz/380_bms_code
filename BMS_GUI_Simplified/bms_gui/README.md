# APS380 Group 11 — 4S BMS PC Interface

Live monitor and CSV logger for the STM32G474 BMS over CAN.

## Run
```
pip install -r requirements.txt
python main.py
```
Pick **Simulator** → **Connect** to try it without hardware.

**Replay file** plays back a recording: either one of the test scenarios in `test_data/`
(a normal cycle plus one for each fault type; see `test_data/README.md`) or a CSV the app logged
from the real board. Use **Speed** to fast-forward. The simulator sends frames through the
same decoder the real CAN link uses.

## Real hardware
Choose **CAN adapter**, then set the interface, channel and bitrate to match your USB-CAN adapter:

| Adapter | Interface | Channel example |
|---|---|---|
| **DSD Tech SH-C30A** (candleLight firmware) | `gs_usb` | `0` |
| CANable / slcan firmware | `slcan` | `COM3` (Windows), `/dev/ttyACM0` |
| CANable / candleLight firmware | `gs_usb` | `0` (needs libusb on Windows) |
| PEAK PCAN-USB | `pcan` | `PCAN_USBBUS1` |
| Linux SocketCAN | `socketcan` | `can0` |

Before using the GUI, check the adapter and see the raw frames with:
```
python tools/can_check.py                    # SH-C30A / candleLight at 500 kbit/s
python tools/can_check.py -i slcan -c COM5   # slcan adapters
```

The bitrate must match the STM32 FDCAN setting (default here is 500 kbit/s). A 120 Ω terminator is needed at each end of the bus.

## Protocol
The GUI reads the frames the team firmware (`can_bms.c`) already sends, every 200 ms.
The layout is defined in `protocol.py`; change it there if the firmware changes.

| ID | Bytes | Content |
|---|---|---|
| 0x100 | 0–7 | cell 1–4 voltage, uint16 mV |
| 0x101 | 0–1 | stack voltage, uint16, 10 mV |
| | 2–3 | current, int16, mA (+ = charge) |
| | 4 | BQ76952 FET_Status (bit0 CHG, bit2 DSG) |
| | 5 | BQ76952 Safety_Status_A (CUV, COV, OCC, OCD1, OCD2, SCD) |
| | 6 | balancing mask |
| | 7 | BQ76952 die temperature, int8 °C → **T1** |
| 0x102 | 0–1 | hybrid SOC, uint16, 0.1 % → **SOC - BMS IC** |
| | 2–3 | MCU coulomb-count SOC, uint16, 0.1 % → **SOC - STM32 coulomb** |
| | 4–6 | TS1, TS2, TS3 thermistors, int8 °C → **T2, T3, T4** |
| | 7 | flags: bit0 SOC valid, bit1 OCV sync, bits2–4 TS1–TS3 valid |

Values whose valid flag is clear show as n/a. The last frame of each cycle is the heartbeat:
0x102 on current firmware, or 0x101 on older firmware that doesn't send 0x102 (the GUI works
with both). A gap of more than 1 s shows "No heartbeat". The firmware doesn't accept commands,
so the GUI is monitor-only (no command buttons).

The simulator and replay files aren't limited by this format: they also carry SOC, four
temperatures and the temperature faults, so you can try every part of the GUI.

## Fault guide and pop-ups
The **Fault guide** tab explains every protection fault: what it means, common causes, which FET the
BMS opens, and what to do. A light on each entry shows its live state. When a new fault bit appears in
the board's data, a pop-up shows in the bottom-right corner with a short description. It disappears when the
fault clears, or when you press Dismiss. The text lives in `FAULT_INFO` in `protocol.py`; edit it
there to match your thresholds and firmware.

## Graphs
Three tabs: **Cell voltages**, **Pack V / I** and **Balancing**. The Balancing tab is a logic-style
plot: each cell's line steps up to ON (in that cell's colour) while the BQ76952 is bleeding it. Left-drag pans, right-drag or the mouse wheel zooms.
**Reset view** (top right of the graphs) undoes any panning and zooming and goes back to the
default view that follows the live data.

## Warning limits
The **Warning limits** box (temperature high/low, max charge/discharge current) and the cell UV/OV/Δ
boxes only change what the GUI highlights. Values past a limit turn red, a dashed line marks the limit
on the graph, and the Warnings strip along the bottom lists each active warning with a short description (fixed height, so the graph never shrinks). The real protection trip points live
in the BMS IC and STM32 firmware.

## Fonts
IBM Plex Sans / Mono are bundled in `fonts/` (SIL Open Font License) and loaded at startup, so
the app looks the same on every PC.

## Requirement mapping
- **M1–M3**: per-cell voltage, current, and temperature readouts; the CSV log holds the data to compare against DMM/reference readings.
- **S1/S2**: SOC readouts for the BMS IC and STM32 estimates (from CAN frame 0x102).
- **P1/P3**: fault lamps, FET state, and balancing status per cell.
