#!/usr/bin/env python3
"""Live CAN telemetry decoder for the APS380 4S BMS (500 kbps Classic CAN)."""

import argparse
import struct
import sys
import time

CAN_ID_CELLS = 0x100
CAN_ID_PACK = 0x101

FAULT_FLAGS = [
    (1 << 2, "CUV"),
    (1 << 3, "COV"),
    (1 << 4, "OCC"),
    (1 << 5, "OCD1"),
    (1 << 6, "OCD2"),
    (1 << 7, "SCD"),
]


class BMSDecoder:
    def __init__(self):
        self.cells_mv = [0, 0, 0, 0]
        self.stack_v = 0.0
        self.current_a = 0.0
        self.fet_status = 0
        self.faults = 0
        self.bal_mask = 0
        self.temp_c = 0

    def update(self, arb_id: int, data: bytes) -> bool:
        if len(data) != 8:
            return False

        if arb_id == CAN_ID_CELLS:
            self.cells_mv = list(struct.unpack("<HHHH", data))
            return False  # Print complete summary once 0x101 arrives

        if arb_id == CAN_ID_PACK:
            stack_10mv, cur_ma, fet, flt, bal, temp_c = struct.unpack("<HhBBBb", data)
            self.stack_v = stack_10mv / 100.0
            self.current_a = cur_ma / 1000.0
            self.fet_status = fet
            self.faults = flt
            self.bal_mask = bal
            self.temp_c = temp_c
            return True

        return False

    def format_line(self) -> str:
        chg = "ON" if (self.fet_status & 0x01) else "OFF"
        dsg = "ON" if (self.fet_status & 0x04) else "OFF"

        bal_cells = [f"C{i+1}" for i in range(4) if (self.bal_mask & (1 << i))]
        bal_str = ",".join(bal_cells) if bal_cells else "None"

        active_faults = [name for mask, name in FAULT_FLAGS if (self.faults & mask)]
        flt_str = ",".join(active_faults) if active_faults else "OK"

        c_str = " ".join(f"C{i+1}:{mv/1000:.3f}V" for i, mv in enumerate(self.cells_mv))
        return (
            f"[{time.strftime('%H:%M:%S')}] "
            f"{c_str} | Pack:{self.stack_v:5.2f}V | I:{self.current_a:+6.2f}A | "
            f"CHG:{chg:3s} DSG:{dsg:3s} | BAL:{bal_str:5s} | T:{self.temp_c:2d}C | FLT:{flt_str}"
        )


def run_demo():
    """Offline test using raw sample frames matching STM32 can_bms.c packing."""
    dec = BMSDecoder()
    # C1=3.850V, C2=3.865V, C3=3.842V, C4=3.880V
    sample_cells = bytes.fromhex("0A 0F 19 0F 02 0F 28 0F")
    # Pack=15.44V, I=-1.250A, CHG+DSG ON (0x05), Faults=0x00, BAL=C4 (0x08), Temp=27C
    sample_pack = bytes.fromhex("08 06 1E FB 05 00 08 1B")

    print("Running offline CAN decoder self-test (no adapter required):")
    dec.update(CAN_ID_CELLS, sample_cells)
    if dec.update(CAN_ID_PACK, sample_pack):
        print(dec.format_line())


def main():
    parser = argparse.ArgumentParser(description="APS380 4S BMS CAN Monitor")
    parser.add_argument("--demo", action="store_true", help="Decode sample frames offline")
    parser.add_argument(
        "--interface",
        default="slcan",
        choices=["slcan", "gs_usb", "socketcan"],
        help="python-can interface (Windows SH-C30A: slcan or gs_usb; Linux: socketcan)",
    )
    parser.add_argument(
        "--channel",
        default="COM4",
        help="Adapter port/channel (e.g., COM4 for slcan, 0 for gs_usb, can0 for socketcan)",
    )
    parser.add_argument("--bitrate", type=int, default=500000, help="CAN bitrate (default 500000)")
    args = parser.parse_args()

    if args.demo:
        run_demo()
        return

    try:
        import can
    except ImportError:
        print("Missing library. Run: pip install python-can pyserial")
        sys.exit(1)

    print(f"Listening on {args.interface}:{args.channel} @ {args.bitrate} bps (Ctrl+C to stop)...")
    dec = BMSDecoder()
    with can.Bus(interface=args.interface, channel=args.channel, bitrate=args.bitrate) as bus:
        try:
            for msg in bus:
                if dec.update(msg.arbitration_id, bytes(msg.data)):
                    print(dec.format_line())
        except KeyboardInterrupt:
            print("\nStopped.")


if __name__ == "__main__":
    main()