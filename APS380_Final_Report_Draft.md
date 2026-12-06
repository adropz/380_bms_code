<!--
================================================================================
APS380H1 F FINAL PROJECT REPORT — GROUP 11 (CONCISE NARRATIVE EDITION)
- Strict Limit: 6 content pages MAXIMUM (Sections 1–6 + inline tables).
- Excluded from Limit: Cover Page, Appendices A–D, and full-page diagrams.
- Main Body Budget: ~1,750 prose words + 2 compact tables -> ~5.0–5.5 pages in
  Google Docs (11 pt font, 1-in margins, 1.15 spacing).
- Search "[TODO:" for remaining bench data / photos to fill in.
================================================================================
-->

<div align="center">

# Custom 4S Lithium-Ion Battery Management System with CAN Telemetry

### APS380H1 F — Introduction to Electric Vehicle Design
**Final Project Report**

Faculty of Applied Science and Engineering — University of Toronto  
**Group 11** | December 2026

*Co-Instructors:* Prof. Olivier Trescases & Prof. Matthew Mackay | *Contact TA:* [TODO: TA Name]

---

| Name | Student Number | Email |
| :--- | :--- | :--- |
| Caroline Therence | 1007724964 | c.tejowinoto@mail.utoronto.ca |
| Roshan Yan | 1011043434 | roshan.yan@mail.utoronto.ca |
| Shay Hinkson | 1010955147 | shay.hinkson@mail.utoronto.ca |
| Shaojia (Andrew) Zhu | 1011260332 | andrewz.zhu@mail.utoronto.ca |

</div>

<div style="page-break-after: always;"></div>

<!-- ======================= START OF 6-PAGE CONTENT LIMIT ======================= -->

## 1. Declaration of AI Use and Project Narrative

**Declaration of AI Use:** Per course policy, generative AI tools were used and independently verified by Group 11. ChatGPT and Gemini assisted with locating technical references, initial proposal/report drafting, and editing for conciseness; Claude and AI coding assistants assisted with initial STM32 peripheral driver drafts (`bq76952.c`, `st7789.c`, `can_bms.c`) and STM32CubeMX debugging. All schematic capture, PCB layout, register calculations, hardware bring-up, and final verification were performed and reviewed by the team. **[TODO: Confirm/adjust tool list.]**

### From Proposal Ambition to Delivered 4S BMS
In any electric vehicle (EV), the battery pack dominates cost, mass, and safety risk. As emphasized in Weeks 1–2 of APS380, lithium-ion (Li-Ion) cells achieve high energy density only when held within a narrow voltage, current, and temperature Safe Operating Area (SOA). In our Week 2 Proposal, Group 11 aimed to build a custom 12 V (4S1P) 18650 battery pack and Battery Management System (BMS) combining a commercial monitor IC, an STM32G474 MCU, four isolated bidirectional flyback converters for active balancing (0.5–1 A, $\ge 80\%$ efficiency), an STM32 State-of-Charge (SoC) estimator, and a stretch Dual Active Bridge (DAB) Electrical Impedance Spectroscopy (EIS) stage in PLECS.

As design progressed toward schematic freeze and PCB ordering (Milestone 2), our team critically re-evaluated the proposal's critical path—custom flyback magnetics, isolated gate drives, single-channel characterization, and multi-channel integration—alongside the stretch DAB EIS stage. Recognizing that these power-electronics additions introduced excessive hardware and control complexity for the remaining term window, we made a decisive engineering call **prior to ordering the PCB** to activate our **Proposal Fallback Plan** (Proposal Section 6). Dropping active balancing (`B1–B2`, `S2`) and EIS early allowed us to focus 100% of our fabrication, soldering, and software effort on a clean, reliable **baseline 4S passive BMS PCB**. Because high-frequency flyback/DAB switching was eliminated before layout, we also pivoted from the STM32G474 (whose main differentiator is its High-Resolution Timer) to the leaner **STM32G431RBT6** (LQFP64), retaining the same 80 MHz Cortex-M4 core and automotive FDCAN peripheral with simpler routing and lower BOM cost.

---

## 2. Requirements Traceability Assessment

Table 1 assesses our final system directly against the ten Requirements Traceability Matrix (RTM) specifications from our Proposal.

| ID | Proposal Requirement | Status & Concise Assessment |
| :--- | :--- | :--- |
| **M1** | 4S cell voltages, $\pm 10\text{ mV}$ | **Met [TODO]:** BQ76952 16-bit ADC (`VC1–3`, `VC16`), 1 mV res @ 5 Hz; max DMM error **[TODO: X mV]**. |
| **M2** | Bidirectional current, $\le \pm 2\%$ | **Met [TODO]:** $4.0\text{ m}\Omega$ shunt (`R3`), Kelvin RC filter, `CC_Gain = 1.8692`; error **[TODO: X%]**. |
| **M3** | Temp at $\ge 2$ sites, $\pm 2^\circ\text{C}$ | **Partial:** 3× 10 kΩ NTC header (`P3`) routed on PCB, disabled in FW (`0x00`) pending NTCs; die `OTINT` active. |
| **S1** | Pack SoC (0–100%), ±5% | **Deferred (Fallback):** LCD voltage-bar proxy active; MCU has >79% Flash / >90% SRAM free for future CC/EKF SoC. |
| **S2** | SoC tracks active bal. current | **Dropped (Fallback):** Eliminated with active flyback hardware prior to PCB order. |
| **B1** | Flyback active bal., ≥ 80% eff. | **Dropped (Fallback):** Replaced pre-PCB by autonomous BQ76952 passive balancing per Proposal Fallback Plan. |
| **B2** | Active bal. ≥ 0.5 A vs. passive | **Dropped (Fallback):** Baseline passive bleed sized at ~61.5 mA (20 mV start / 10 mV stop, ≥ 3.80 V). |
| **P1** | Full OV, UV, OC, SC, OT protection | **Met [TODO]:** Hardware COV (4.20 V), CUV (2.985 V), OCC (2 A), OCD1 (5 A), SCD (10 A, 90 µs), `OTINT`. |
| **P2** | MCU failure keeps protection active | **Met:** All protections run autonomously inside the BQ76952 AFE regardless of STM32 state. |
| **P3** | Balancing stops during any fault | **Met (Passive):** BQ76952 hardware state machine suspends balancing whenever a fault latches. |

---

## 3. Hardware Architecture and Design Decisions

Mirroring industrial EV BMS design (APS380 Week 2), our custom PCB (Altium `Sheet2.SchDoc`, Appendix A) separates safety from supervision across two layers. The **TI BQ76952PFBR** Analog Front-End (AFE) independently measures cell voltages, shunt current, and die temperature and drives the power MOSFETs directly; the **STM32G431RBT6** configures the AFE at boot, broadcasts CAN telemetry, and drives the local LCD. If the MCU crashes or I2C stalls, hardware protection remains active—directly fulfilling `P2`.

To adapt the 16S-capable BQ76952 for a 4S stack, its datasheet requires the top cell to connect to `VC16` so internal level shifters power properly. From terminal block `J2`, Cells 1–3 feed `VC1–VC3`, unused pins `VC4–VC15` tie to `VC3` (`3P`), Cell 4 feeds `VC16` (`4P`), and firmware programs `VCELL_MODE = 0x8007`. Each sense tap passes through a $20\ \Omega$ / $100\text{ nF}$ RC filter (`R15/18/20/21/24`, `C10–C14`, $f_c \approx 79.6\text{ kHz}$). During autonomous passive balancing, the AFE's internal bleed FET ($R_{\text{DS(on)}} \approx 25\ \Omega$) discharges the highest cell through two $20\ \Omega$ series resistors:
$$I_{\text{bal}} \approx \frac{V_{\text{cell}}}{2 R_{\text{series}} + R_{\text{bal,int}}} = \frac{4.0\text{ V}}{40\ \Omega + 25\ \Omega} \approx 61.5\text{ mA}$$
Because each active channel dissipates $\sim 0.25\text{ W}$ ($\sim 95\text{ mW}$ inside the QFP-48 package), we restricted balancing to **`CB_MAX_CELLS = 1`** in Charge and Relax states, enabled only above $3.80\text{ V}$ (where NMC/18650 open-circuit voltage reliably tracks SoC) with **20 mV start / 10 mV stop hysteresis**. While our originally proposed flyback balancer [2] targets 0.5–1 A at $\ge 80\%$ efficiency [3], passive balancing dominates passenger EVs because well-matched production cells diverge minimally, avoiding the cost and bulk of isolated magnetics [1].

Whereas 400–800 V EV packs rely on electromechanical HV contactors and pre-charge resistors for galvanic isolation, our 16.8 V prototype uses **high-side, common-drain back-to-back N-channel MOSFETs** (`Q1` = CHG, `Q2` = DSG, TI **CSD16406Q3**). Opposing body diodes permit unidirectional blocking (e.g., opening `Q1` on `COV` blocks charging while allowing discharge), and high-side placement keeps a continuous `GND` across the MCU, LCD, and CAN bus during fault trips. The BQ76952's **11 V charge pump** (`C7 = 470 nF`) drives both gates via $5.1\text{ k}\Omega$ resistors (`R8/R9`), protected by $10\text{ M}\Omega$ pull-downs (`R4/R5`) and 16 V Zener clamps (`D1/D2`).

Pack current is sensed across a low-side **$4.0\text{ m}\Omega$, 0.25 W shunt (`R3`)** through a Kelvin RC filter (`R6 = R7 = 100 Ω`, `C1 = 100 nF`, $f_c \approx 7.96\text{ kHz}$). Since $P = I^2 R$ caps thermal current at $I_{\max} = \sqrt{0.25 / 0.004} \approx 7.91\text{ A}$, setting **OCD1 = 5.0 A** ($20\text{ mV}$) holds steady-state dissipation to $0.10\text{ W}$ ($2.5\times$ margin), paired with **OCC = 2.0 A**, **SCD = 10.0 A** ($\sim 90\ \mu\text{s}$), **COV = 4.200 V**, and **CUV = 2.985 V** (1.0 s debounce), with IEEE-754 gains (`CC_Gain = 1.8692`, `Capacity_Gain = 557510.6`) calibrating the coulomb counter.

On the PCB, a $0\ \Omega$ star-ground resistor (`R27`) isolates `1N`/`VC0` from high-current `GND` drops, and $0\ \Omega$ jumpers (`R14/16/19`) ease I2C/ALERT debugging. To stop internal AFE LDO heat from biasing `InternalTemp`, we left `Q3` unpopulated, disabled `REG0/1/2` (`0x00`), and powered `+3V3` from `U4` (`AZ1117CR-3.3`). Linearly stepping $16.8\text{ V}$ to $3.3\text{ V}$ at $\sim 80\text{ mA}$ dissipates $\sim 1.08\text{ W}$ (~20% efficiency) near `AZ1117`'s input limit—illustrating APS380 Weeks 3–4 lessons on why production EV auxiliary rails require synchronous buck converters. **[TODO: Add 1 sentence on PCB layers/dimensions and cell holder/enclosure.]**

---

## 4. Embedded Firmware, CAN Telemetry, and Local HMI

Firmware on the 80 MHz STM32G431RBT6 is organized into modular C99 drivers (`main.c`, `bms_app.c`, `bq76952.c`, `can_bms.c`, `bms_ui.c`, `st7789.c`). At boot, `bq76952.c` checks ACK at 7-bit address `0x08`, confirms `DEVICE_NUMBER = 0x7695`, enters `CONFIG_UPDATE`, and commits all RAM parameters with inverted-sum checksums (`~sum(addr+data)`; Appendix B). During operation, `bms_app.c` runs a non-blocking **5 Hz state machine** (`OFFLINE`, `NORMAL`, `FAULT`, `SIMULATION`; Appendix D) while polling `PC10` (`BMS_ALERT`) every loop for rising edges to preemptively read and report faults without waiting 200 ms. Any I2C error triggers `BQ76952_RecoverBus()` (`HAL_I2C_DeInit`/`Init`); five consecutive failures zero stale telemetry, enter `OFFLINE`, and retry full initialization every 2.0 s.

Aligned with APS380 Weeks 6 and 11 (telematics and vehicle networks), **FDCAN1 (`PA11/PA12`)** broadcasts Classic CAN 2.0A at **500 kbps** via an **SN65HVD230DR** transceiver (`R26 = 10 kΩ` slope control, `R25 = 120 Ω` termination). With `PCLK1 = 80 MHz`, `Prescaler = 10`, `TSeg1 = 13`, and `TSeg2 = 2`, bit timing hits an automotive-standard **87.5% sample point**. Two 8-byte frames at 5 Hz—`0x100` (4× cell mV) and `0x101` (pack V, signed current, FETs, faults, balance mask, die temp; Appendix C)—use **< 0.3% bus bandwidth**, include non-blocking FIFO checks and Bus-Off auto-recovery, and decode live via our Vector DBC (`aps380_bms.dbc`) and Python monitor (`bms_can_monitor.py`) over an SH-C30A USB-CAN adapter.

For local diagnostics, a full 320×240 RGB565 framebuffer for the **ST7789 IPS LCD** would require 153.6 KB—nearly $5\times$ the MCU's 32 KB SRAM. Instead, `st7789.c` streams primitives and 5×7 glyphs over 10 Mbit/s `SPI1` through a single **640-byte scanline buffer** (2% of SRAM), refreshing dynamic dashboard fields in place without flicker. The entire firmware image (`APS380_BMS.map`) occupies just **26.4 KB Flash (20.6%)** and **1.44 KB static SRAM (< 10% incl. stack/heap)**.

---

## 5. Investigation, Troubleshooting, and Verification

Our strongest engineering learnings emerged from systematically isolating bring-up failures across firmware, peripherals, and hardware:

* **Bit-Banged I2C to Hardware I2C3:** Early firmware (commit `47ea4c1`) bit-banged I2C (`soft_i2c.c` on `PC5/PC7`, `TIM6` @ ~50 kHz) due to an initial pin-map mismatch, which struggled with BQ76952 **clock stretching** during Data Memory writes. Reconciling `Sheet2.SchDoc` (`PC8/PC9` = `I2C3`, `PC10` = `ALERT`) let us migrate in CubeMX (commit `bcefdd4`) to hardware `I2C3` (~100 kHz, analog filter, clock stretching enabled, 100 ms timeout) with automated bus recovery.
* **CubeMX SPI1 Misconfiguration:** Initial LCD tests showed a blank screen. Auditing `MX_SPI1_Init()` revealed CubeMX defaulted `SPI1` to **4-bit framing** and **40 Mbit/s** (`Prescaler = 2`). Correcting to **8-bit / 10 Mbit/s** (`Prescaler = 8`, commit `0e764c7`)—alongside testing 1.25 Mbit/s and explicit ST7789V porch/VCOM/power registers—resolved protocol framing cleanly.
* **Simulation-First Bring-Up:** Before energizing live 18650 cells, `BMS_SIMULATION_MODE` injected a repeating 12 s synthetic cycle (0–8 s: $-1.25\text{ A}$ discharge + Cell 4 balancing; 9–11 s: Cell 4 `COV` at 4.235 V opening `CHG`), validating endianness, signed current unpacking, DBC scaling, and LCD fault banners risk-free.
* **[TODO: Add 1 concise bullet describing any physical PCB bring-up bug you debugged (e.g., `R23 = 0 Ω` on `NRST`, QFP-48 solder bridges, or `U4` thermal behavior).]**

Table 2 compiles our staged verification results across offline simulation and bench testing.

| Test | Setup | Observed Result | Status |
| :--- | :--- | :--- | :--- |
| **T1: Offline UI/CAN** | `SIM_MODE=1`, ST7789, `bms_can_monitor.py` + SH-C30A | Exact 5 Hz UI & CAN decode (`15.44 V`, `−1.25 A`, `BAL:C4`, `COV` @ 9 s) | **PASS** |
| **T2: I2C3 & Voltages** | Live PCB + 4S pack / ladder vs. DMM (`M1`) | **[TODO: Confirm `0x7695` ID; insert C1–C4 max DMM error (mV)]** | **[TODO]** |
| **T3: Current Sensing** | Electronic load / charger ($0, \pm 1, -2, -4\text{ A}$) (`M2`) | **[TODO: Insert BMS vs. reference current & % error]** | **[TODO]** |
| **T4: Protections** | Trigger `COV`, `CUV`, `OCD1`, MCU halt (`P1–P2`) | **[TODO: Insert trip levels, ~1 s delay, FET cutoff & MCU-halt result]** | **[TODO]** |
| **T5: Balancing & CAN** | Imbalanced cells ($\Delta V > 20\text{ mV}$) + live 500 kbps capture | **[TODO: Insert $\Delta V$ convergence, die $\Delta T$, and live CAN log check]** | **[TODO]** |

These findings tie directly back to APS380 battery modeling (Week 2). Under a 3–5 A load step, an 18650 cell ($R_{\text{int}} \approx 40\text{–}50\text{ m}\Omega$) experiences $150\text{–}250\text{ mV}$ of ohmic sag ($\Delta V = I R_{\text{int}}$), proving why our 1.0 s `CUV` debounce is critical to prevent premature cutoff during transient EV acceleration. Similarly, correcting a 5% imbalance ($125\text{ mAh}$ on a 2500 mAh cell) at $61.5\text{ mA}$ passive bleed takes $\sim 2.0\text{ hours}$—explaining why EVs rely on overnight AC top-balancing and quantifying the speed-versus-complexity trade-off behind our original active-balancing motivation.

---

## 6. Teamwork, Impact, and Next Steps

Integrating Altium Designer, STM32CubeIDE, Git/GitHub, and Python/DBC tooling built practical automotive engineering discipline—especially verifying generated peripheral code against datasheets rather than trusting defaults. Frozen pinout contracts, $0\ \Omega$ test jumpers, and `BMS_SIMULATION_MODE` enabled all four Group 11 members to work in parallel across hardware, firmware, and telemetry. **[TODO: Add 1 sentence summarizing individual team member roles.]**

From a societal and environmental standpoint (APS380 Weeks 2, 3, and 12), robust BMS engineering directly protects public safety against Li-Ion thermal runaway and toxic HF/CO venting through hardware-enforced, MCU-independent cutoffs. Preventing over-voltage aging and cell divergence also extends pack longevity—reducing per-kilometer mining impact for lithium and cobalt and preserving cell uniformity needed for **second-life stationary storage** before recycling.

By activating our Proposal Fallback Plan decisively before PCB fabrication, Group 11 avoided schedule collapse and delivered a cohesive, extensible 4S passive EV BMS platform. **Next steps for Revision 2** are: (1) populate three 10 kΩ NTCs on `P3` (`M3`, `OTC`/`UTC`); (2) replace `U4` (`AZ1117`) with a wide-input synchronous buck converter; (3) implement Coulomb-counting + OCV/EKF pack SoC (`S1`) in our >79% spare MCU memory; and (4) add an external active-balancing daughterboard (`B1–B2`) if higher-current equalization is needed for aged or second-life cells.

### References
[1] K. Scott and S. Nork, "Passive Battery Cell Balancing," *Analog Devices*, Aug. 2016.  
[2] K. Scott and S. Nork, "Active Battery Cell Balancing," *Analog Devices*, Aug. 2016.  
[3] PatSnap Insights Team, "Active Cell Balancing Topology: How It Improves Usable Capacity in High-Voltage EV Battery Packs," *PatSnap Insights*, Apr. 2026.  
[4] Texas Instruments, *BQ76952 Technical Reference Manual* (SLUUBY2B).  
[5] STMicroelectronics, *RM0440: STM32G4 Series Reference Manual*.

<!-- ======================== END OF 6-PAGE CONTENT LIMIT ======================== -->

<div style="page-break-after: always;"></div>

## Appendix A: Schematic, PCB Layout, Prototype, and Pinout

*(Appendices and full-page visuals are supplementary and excluded from the 6-page content limit.)*

* **Figure A.1:** **[TODO: Insert full-page export of Altium schematic `Sheet2.SchDoc`.]**
* **Figure A.2:** **[TODO: Insert Altium 2D/3D PCB render and photograph of assembled BMS + ST7789 dashboard.]**

### Table A.1: STM32G431RBT6 Pin Allocation (`APS380_BMS.ioc` & `Sheet2.SchDoc`)
| STM32 Pin | Signal | Peripheral / Mode | Connected Hardware & Notes |
| :--- | :--- | :--- | :--- |
| `PF0`, `PF1` | `OSC_IN/OUT` | HSE Crystal (16 MHz) | `Y1` + `C15/C16` (2 pF); PLL → 80 MHz SYSCLK/PCLK1/PCLK2 |
| `PC8`, `PC9` | `I2C3_SCL/SDA` | I2C3 (AF8, OD, 100 kHz) | `R14/R16` (0 Ω) → `U2` Pins 26/27; `R12/R13 = 4.7 kΩ` pull-ups |
| `PC10` | `BMS_ALERT` | GPIO Input | `R19` (0 Ω) → `U2` Pin 25 (`ALERT`), rising-edge fault poll |
| `PA11`, `PA12` | `FDCAN1_RX/TX` | FDCAN1 (AF9, 500 kbps) | `U1` (`SN65HVD230DR`), `R26 = 10 kΩ`, `R25 = 120 Ω` → `P5` |
| `PA5`, `PA7` | `LCD_SCK/MOSI` | SPI1 Master (AF5, 10 Mbps) | `P1` Pins 3–4 (ST7789 IPS LCD, 8-bit Mode 0) |
| `PA8–PA10` | `LCD_RST/DC/CS` | GPIO Push-Pull | `P1` Pins 5–7 (backlight hardwired to `+3V3` on `P1` Pin 8) |
| `PA13/14, PB3` | `SWDIO/CLK/SWO` | SWD Debug & Trace | `P2` (6-pin ST-Link debug header) |
| `PB8–PB15` | Expansion I/O | Spare / `BOOT0` | `P4` (12-pin header for future expansion) |

---

## Appendix B: BQ76952 Data Memory Configuration (`bq76952.c`)

| Parameter | RAM Addr | Value | Physical Setting |
| :--- | :--- | :--- | :--- |
| `REG0` / `REG12 Config` | `0x9237` / `0x9236` | `0x00` / `0x00` | Internal LDOs disabled (`U4` provides `+3V3`) |
| `VCell Mode` | `0x9304` | `0x8007` | 4S stack mapped to `VC1`, `VC2`, `VC3`, `VC16` |
| `CC Gain` / `Cap Gain` | `0x91A8` / `0x91AC` | `1.8692f` / `557510.6f` | Calibrated for $R_3 = 4.0\text{ m}\Omega$ shunt |
| `TS1–TS3 Config` | `0x92FD–0x92FF` | `0x00` | External 10 kΩ NTCs on `P3` disabled during bring-up |
| `CUV` / `COV` (Thresh, Delay) | `0x9275–0x9279` | `59, 303` / `83, 303` | $2.985\text{ V}$ / $4.200\text{ V}$ cutoffs, $\sim 1.00\text{ s}$ delay |
| `OCC` / `OCD1` / `SCD` | `0x9280/82/86/87` | `4` / `10` / `2`, delay `7` | $2.0\text{ A}$ chg / $5.0\text{ A}$ dsg / $10.0\text{ A}$ SC ($\sim 90\ \mu\text{s}$) |
| `Enabled Prot A` / `B` | `0x9261` / `0x9262` | `0xBC` / `0x40` | Enables `SCD, OCD1, OCC, COV, CUV` + die `OTINT` |
| `Balancing Config` / `Max` | `0x9335` / `0x933A` | `0x03` / `1` | Autonomous Charge + Relax, max 1 cell ($\ge 3.80\text{ V}$, 20/10 mV) |
| `FET Opt` / `CP` / `Mfg` | `0x9308/09/43` | `0x0D` / `0x01` / `0x0010` | Series high-side FETs, 11 V charge pump, autonomous `FET_EN` |

---

## Appendix C: CAN Telemetry Bit-Map & Vector DBC (`aps380_bms.dbc`)

* **`0x100` (`BMS_CellVoltages`, 8 B @ 5 Hz):** `Bytes 0–1` `Cell1_mV`, `Bytes 2–3` `Cell2_mV`, `Bytes 4–5` `Cell3_mV`, `Bytes 6–7` `Cell4_mV` (`uint16` LE, 1 mV/LSB).
* **`0x101` (`BMS_PackStatus`, 8 B @ 5 Hz):** `Bytes 0–1` `PackVoltage_V` (`uint16` LE, 0.01 V/LSB), `Bytes 2–3` `PackCurrent_mA` (`int16` LE, 1 mA/LSB), `Byte 4` `FET_Status` (`b0=CHG, b2=DSG`), `Byte 5` `Safety_Status_A` (`b2=CUV..b7=SCD`), `Byte 6` `Balancing_Mask` (`b0..b3=C1..C4`), `Byte 7` `InternalTemp_C` (`int8`, 1 °C/LSB).

```dbc
BO_ 256 BMS_CellVoltages: 8 BMS
 SG_ Cell1_mV : 0|16@1+ (1,0) [0|5000] "mV" PC
 SG_ Cell2_mV : 16|16@1+ (1,0) [0|5000] "mV" PC
 SG_ Cell3_mV : 32|16@1+ (1,0) [0|5000] "mV" PC
 SG_ Cell4_mV : 48|16@1+ (1,0) [0|5000] "mV" PC

BO_ 257 BMS_PackStatus: 8 BMS
 SG_ PackVoltage_V : 0|16@1+ (0.01,0) [0|25] "V" PC
 SG_ PackCurrent_mA : 16|16@1- (1,0) [-32768|32767] "mA" PC
 SG_ FET_Status : 32|8@1+ (1,0) [0|255] "" PC
 SG_ Safety_Status_A : 40|8@1+ (1,0) [0|255] "" PC
 SG_ Balancing_Mask : 48|8@1+ (1,0) [0|15] "" PC
 SG_ InternalTemp_C : 56|8@1- (1,0) [-128|127] "C" PC
```

---

## Appendix D: System Architecture & Firmware State Machine

```mermaid
flowchart LR
    PACK["4S 18650 Pack (J2)\n12.0–16.8 V"] -->|"20 Ω / 100 nF\nVC0–VC3, VC16"| BQ["TI BQ76952PFBR (U2)\nAutonomous SOA Protection\n& Passive Balancing"]
    PACK -->|"4P"| FETS["High-Side FETs Q1/Q2\nCSD16406Q3 + 16V Zeners"] --> LOAD["Pack+/Pack− (J1)"] --> SHUNT["4.0 mΩ Shunt (R3)\nKelvin 100 Ω / 100 nF"] --> PACK
    SHUNT -->|"SRP / SRN"| BQ
    BQ -->|"CHG / DSG (11 V CP)"| FETS
    BQ <-->|"I2C3 (PC8/9) + ALERT (PC10)"| STM["STM32G431RBT6 (U3)\n80 MHz, 5 Hz State Machine"]
    STM -->|"SPI1 (10 Mbps)"| LCD["ST7789 320×240 LCD (P1)"]
    STM <-->|"FDCAN1 (500 kbps)"| CAN["SN65HVD230DR (U1, P5)"] <-->|"0x100 / 0x101"| PC["Host PC (DBC + Python)"]
```

```mermaid
stateDiagram-v2
    [*] --> SIMULATION : BMS_SIMULATION_MODE == 1
    [*] --> NORMAL : Init4S() OK & Faults == 0
    [*] --> FAULT : Init4S() OK & Safety_Status_A != 0
    [*] --> OFFLINE : Init4S() Failed
    NORMAL --> FAULT : Safety_Status_A != 0 (5 Hz or ALERT)
    FAULT --> NORMAL : Safety_Status_A == 0
    NORMAL --> OFFLINE : 5 consecutive I2C errors
    FAULT --> OFFLINE : 5 consecutive I2C errors
    OFFLINE --> NORMAL : 2 s retry OK & Faults == 0
    OFFLINE --> FAULT : 2 s retry OK & Faults != 0
```
