# Python reference (pyusb / libusb)

The easiest way to prove the hardware path on Linux or macOS. Two small scripts.

> Verified end-to-end against a real IC-R8600.

## Setup

```bash
# libusb: Linux → sudo apt install libusb-1.0-0 ; macOS → brew install libusb
pip3 install pyusb
```

Generate `firmware/spt_seq.json` first — see [`../../firmware/README.md`](../../firmware/README.md).

## Run

```bash
python3 icr8600_load.py            # 0x0022 → 0x0023 (firmware download)
python3 icr8600_stream.py          # configure + read + print a few I/Q samples
```

`icr8600_load.py` replays the firmware transfers (idempotent — says "already
loaded" if the device is already at 0x0023). `icr8600_stream.py` sends the CI-V
startup (including **RF gain MAX — low gain = all zeros**) and prints the sync
offset plus a handful of decoded `I=… Q=…` pairs at 240 kHz / 16-bit.

Edit the constants at the top of `icr8600_stream.py` for frequency, rate, and gain.

## Notes

- These use **synchronous** reads — fine for a smoke test at 240 kHz, but they
  drop data at high rates. For sustained 5.12 MS/s use async libusb
  (`../linux/r8600_iq.c`).
- Linux: you'll want the udev rule from [`../linux/README.md`](../linux/README.md)
  for non-root access.
