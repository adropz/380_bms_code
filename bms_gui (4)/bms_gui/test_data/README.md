# Test recordings

Made-up but physically plausible recordings of a 4S Li-ion pack, in the same CSV format
the app writes when you press **Start logging**. Use them to test the GUI before the
firmware exists.

**How to play one:** Source → **Replay file** → **Choose file…** → pick a file → **Connect**.
Use the **Speed** box to fast-forward. Gaps in the data (file 11) always play in real
time, so the lost-heartbeat warning shows at any speed. Replays loop.

Times below are at 1× speed.

| File | What happens | What you should see |
|---|---|---|
| `01_normal_cycle.csv` (8:41) | Rest → CC/CV charge → rest → drive-cycle discharge → rest. SOC moves 15× faster than real life. | No faults. Balancing lights near the top of charge. STM32 SOC drifts from the IC SOC, then snaps to 100 % at end of charge. T3 warning during discharge bursts if Temp high is below ~49 °C. |
| `02_cell_overvoltage.csv` (1:50) | Charger stuck on at 2 A with balancing off. Cell 4 (smallest capacity) overshoots. | **Cell over-voltage** at ~0:27. CHG FET opens, current drops to 0, cell 4 bar turns red. DSG FET stays on. |
| `03_cell_undervoltage.csv` (1:40) | Driving a nearly empty pack until the weakest cell sags. | **Cell under-voltage** at ~0:28. DSG FET opens, CHG FET stays on. |
| `04_overcurrent_discharge.csv` (0:53) | Normal driving, then a motor stall pulls 12 A for longer than the 0.5 s delay. | **Over-current (discharge)** at ~0:30. DSG FET opens. Current graph shows the 12 A spike, then 0 A. |
| `05_short_circuit.csv` (0:50) | One 85 A spike, like the output being shorted. | **Short circuit** at 0:25. Both FETs open instantly. |
| `06_over_temperature.csv` (3:40) | Hard 8.5 A discharge in a 30 °C room. T3 (FETs/shunt) heats fastest. | T3 warning first (passes 45 °C), then **Over-temperature** at ~1:26 when T3 reaches 60 °C. Both FETs open, then temperatures fall. |
| `07_cold_charging.csv` (1:15) | Pack at −6 °C, then someone plugs the charger in. | **Under-temperature** at 0:15. Charging blocked (CHG FET off) but discharge still works afterwards. Cold warnings for all four sensors. |
| `08_cell_imbalance.csv` (1:45) | Badly matched pack (~110 mV spread) charging slowly. | No faults. "Cells imbalanced" warning the whole time, balancing lights on the high cells. The spread barely closes: an 80 mA passive bleed is tiny next to a 3 Ah cell, which is why active balancing was in the proposal. |
| `09_thermistor_disconnected.csv` (0:55) | T2's connector falls off mid-drive; an open NTC reads −40 °C. Then a charge attempt. | T2 jumps to −40 °C at 0:25, then **Under-temperature** at 0:35 when charging starts. |
| `10_bms_ic_comms_lost.csv` (0:50) | The STM32 loses contact with the BMS IC; readings freeze at the last values. | **BMS IC comms lost** at ~0:25. Graphs go flat, both FETs open. |
| `11_link_dropout.csv` (0:45) | The CAN cable is unplugged for 5 s, then reconnected. | At 0:20 the link light turns red with "No heartbeat" for 5 s, then recovers. No fault, because the board itself is fine. |

To get a fault to clear, press **Clear faults**. That only works on the real board or in
the simulator. A replay shows what was recorded, so commands are ignored.

## Making your own
Edit or add a scenario in `tools/gen_test_data.py`, then run:
```
python tools/gen_test_data.py
```
Protection limits used by the generator are at the top of that file (OV 4.25 V, UV 2.80 V,
OC 5 A charge / 10 A discharge, SC 40 A, OT 60 °C, UT 0 °C for charging).

Recordings from the real board (Start logging) replay the same way, so you can re-watch a
bench test later or compare it with these.
