#!/usr/bin/env python3
"""
IC-R8600 FX2 firmware loader (Linux / macOS, pyusb + libusb).

Replays the ~39 EZ-USB control transfers from ../../firmware/spt_seq.json,
turning the firmware-less boot device (0x0C26:0x0022) into the streaming
device (0x0C26:0x0023) — exactly what Icom's Windows driver does on every
connect. Run this once per physical connect (the FX2 RAM firmware is volatile).

Deps:  pip3 install pyusb    (libusb: `brew install libusb` / `apt install libusb-1.0-0`)
Usage: python3 icr8600_load.py [path/to/spt_seq.json]
"""
import json, os, sys, time
import usb.core

BOOT = (0x0C26, 0x0022)   # firmware-less
RUN  = (0x0C26, 0x0023)   # streaming
HERE = os.path.dirname(os.path.abspath(__file__))
SEQ_PATH = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "..", "firmware", "spt_seq.json")

def main():
    if usb.core.find(idVendor=RUN[0], idProduct=RUN[1]) is not None:
        print("Already in streaming mode (PID 0x0023). Firmware loaded.")
        return
    dev = usb.core.find(idVendor=BOOT[0], idProduct=BOOT[1])
    if dev is None:
        sys.exit("No IC-R8600 boot device (0x0C26:0x0022) found. Power-cycle the [I/Q OUT] USB.")

    if not os.path.exists(SEQ_PATH):
        sys.exit(f"firmware not found: {SEQ_PATH}\nGenerate it first — see firmware/README.md.")
    seq = json.load(open(SEQ_PATH))

    print(f"Downloading firmware ({len(seq)} transfers)...")
    for i, t in enumerate(seq):
        wValue = int(t["wValue"]); payload = bytes.fromhex(t["data"])
        try:
            dev.ctrl_transfer(0x40, 0xA0, wValue, 0, payload, timeout=2000)  # EZ-USB write-to-RAM
        except usb.core.USBError as e:
            # The CPUCS "release reset" writes drop the device off the bus — a
            # pipe/IO error on those specific transfers is expected, not fatal.
            if wValue == 0xE600 and payload == b"\x00":
                print(f"  [{i:2}] E600<-00 release reset (re-enumerating) - ok")
            else:
                print(f"  [{i:2}] transfer failed: {e}")

    print("Waiting for re-enumeration to PID 0x0023...")
    for _ in range(50):
        time.sleep(0.1)
        if usb.core.find(idVendor=RUN[0], idProduct=RUN[1]) is not None:
            print("SUCCESS: device now present as PID 0x0023.")
            return
    print("Did not reappear as PID 0x0023 within 5s — check cabling/power.")

if __name__ == "__main__":
    main()
