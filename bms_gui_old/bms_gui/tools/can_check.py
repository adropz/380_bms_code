"""
Quick check that the CAN adapter works and frames are arriving, before using the GUI.

    python tools/can_check.py                      (SH-C30A / candleLight, 500 kbit/s)
    python tools/can_check.py -i slcan -c COM5     (CANable with slcan firmware)
    python tools/can_check.py -b 250000            (other bitrate)

Prints every frame received, decoded with protocol.py where possible. Ctrl+C to stop.
"""
import argparse
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import protocol as P  # noqa: E402
from canutil import open_bus  # noqa: E402

ap = argparse.ArgumentParser(description="Check a CAN adapter and print received frames")
ap.add_argument("-i", "--interface", default="gs_usb")
ap.add_argument("-c", "--channel", default="0")
ap.add_argument("-b", "--bitrate", type=int, default=500000)
ap.add_argument("-t", "--seconds", type=float, default=0, help="stop after this many seconds (0 = run until Ctrl+C)")
args = ap.parse_args()

print(f"Opening {args.interface} channel {args.channel} at {args.bitrate} bit/s ...")
try:
    bus = open_bus(args.interface, args.channel, args.bitrate)
except Exception as e:  # noqa: BLE001
    print(f"FAILED to open the adapter: {e}")
    sys.exit(1)
print("Adapter open. Waiting for frames (Ctrl+C to stop)...\n")

count, ids, start, last_note = 0, {}, time.time(), time.time()
try:
    while True:
        msg = bus.recv(timeout=0.5)
        now = time.time()
        if msg is not None and not msg.is_error_frame:
            count += 1
            ids[msg.arbitration_id] = ids.get(msg.arbitration_id, 0) + 1
            raw = " ".join(f"{b:02X}" for b in msg.data)
            decoded = P.decode(msg.arbitration_id, msg.data)
            print(f"0x{msg.arbitration_id:03X}  [{msg.dlc}]  {raw:24s}  {decoded if decoded else '(not a BMS frame)'}")
        elif msg is not None and msg.is_error_frame:
            print("error frame on the bus (check bitrate, wiring, termination)")
        if count == 0 and now - last_note > 3:
            print("...no frames yet. Is the board powered, firmware sending, bitrate the same, CANH/CANL the right way round?")
            last_note = now
        if args.seconds and now - start > args.seconds:
            break
except KeyboardInterrupt:
    pass
finally:
    bus.shutdown()
print(f"\n{count} frames received. By ID: " + (", ".join(f"0x{k:03X}: {v}" for k, v in sorted(ids.items())) or "none"))
