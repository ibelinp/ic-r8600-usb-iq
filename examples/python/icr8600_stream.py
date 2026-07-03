#!/usr/bin/env python3
"""
IC-R8600 I/Q streaming smoke-test (Linux / macOS, pyusb + libusb).

  1. (run icr8600_load.py first to get PID 0x0023)
  2. open PID 0x0023, claim interface 0, grab the bulk endpoints
  3. CI-V: enter I/Q mode, set frequency, RF gain MAX, turn I/Q output ON
  4. read EP 0x86, align on the sync marker, print a few decoded samples

This is a validation skeleton, not a production reader (synchronous reads are
fine at 240 kHz but drop data at high rates — use async/libusb, see r8600_iq.c).

Deps:  pip3 install pyusb   (libusb: `brew install libusb` / `apt install libusb-1.0-0`)
"""
import sys, time, struct
import usb.core, usb.util

VID, PID = 0x0C26, 0x0023
EP_IQ, EP_ACK, EP_OUT = 0x86, 0x88, 0x02
ADDR_RADIO, ADDR_PC = 0x96, 0xE0

SAMPLE_RATE_CODE = 0x06     # 06=240k 05=480k 04=960k 03=1.92M 02=3.84M 01=5.12M
BIT_DEPTH_CODE   = 0x00     # 00 = 16-bit, 01 = 24-bit
FREQ_HZ          = 100_000_000
RF_GAIN          = 255      # 0..255 — keep HIGH; low gain = all zeros

def civ_frame(payload):
    frame = bytes([0xFE, 0xFE, ADDR_RADIO, ADDR_PC]) + bytes(payload) + b"\xFD"
    if len(frame) % 2:                       # total length must be even
        frame += b"\xFF"
    return frame

def freq_bcd(hz):
    d = f"{hz:010d}"[::-1]                    # 10 digits, least-significant first
    return bytes(((int(d[i+1]) << 4) | int(d[i])) for i in range(0, 10, 2))

def gain_bcd(level):
    level = max(0, min(255, level))
    return bytes([level // 100, ((level % 100) // 10) << 4 | (level % 10)])

def send_civ(dev, payload, label):
    frame = civ_frame(payload)
    dev.write(EP_OUT, frame, timeout=2000)
    try:
        ack = bytes(dev.read(EP_ACK, 64, timeout=2000))
    except usb.core.USBError:
        ack = b""
    ok = b"\xFB\xFD" in ack
    print(f"  {label:24} tx={frame.hex(' ')}  ack={ack.hex(' ') or '(none)'}  {'OK' if ok else 'NG/none'}")

def align_and_decode_16bit(buf, n=8):
    idx = buf.find(b"\x00\x80\x00\x80")       # sync marker, always followed by I
    if idx < 0:
        print("  no sync marker found yet"); return
    p = idx + 4
    print(f"  sync @ offset {idx}; first {n} I/Q pairs:")
    for _ in range(n):
        if p + 4 > len(buf): break
        I, Q = struct.unpack_from("<hh", buf, p); p += 4
        print(f"    I={I:6d}  Q={Q:6d}")

def main():
    dev = usb.core.find(idVendor=VID, idProduct=PID)
    if dev is None:
        sys.exit("PID 0x0023 not present. Run icr8600_load.py first.")
    dev.set_configuration()
    usb.util.claim_interface(dev, 0)
    print(f"Opened {VID:#06x}:{PID:#06x}")

    print("Configuring stream (order mirrors captured HDSDR traffic):")
    send_civ(dev, [0x1A, 0x13, 0x01, 0x00], "I/Q output OFF (cleanup)")
    send_civ(dev, [0x1A, 0x13, 0x00, 0x01], "enter I/Q mode")
    send_civ(dev, [0x05] + list(freq_bcd(FREQ_HZ)), f"set freq {FREQ_HZ} Hz")
    send_civ(dev, [0x14, 0x02] + list(gain_bcd(RF_GAIN)), f"RF gain {RF_GAIN} (MAX)")
    send_civ(dev, [0x1A, 0x13, 0x02, 0x01], "sub-cmd 02 (HDSDR sends this)")
    send_civ(dev, [0x1A, 0x13, 0x01, 0x01, BIT_DEPTH_CODE, SAMPLE_RATE_CODE], "I/Q output ON")

    print("Reading I/Q for ~1 s...")
    acc = bytearray(); t0 = time.time()
    while time.time() - t0 < 1.0:
        try:
            acc += bytes(dev.read(EP_IQ, 64 * 1024, timeout=1000))
        except usb.core.USBError as e:
            print("  read:", e); break
    print(f"  got {len(acc)} bytes")
    if BIT_DEPTH_CODE == 0x00:
        align_and_decode_16bit(acc)

    send_civ(dev, [0x1A, 0x13, 0x01, 0x00], "I/Q output OFF")
    send_civ(dev, [0x1A, 0x13, 0x00, 0x00], "exit I/Q mode")
    usb.util.release_interface(dev, 0)

if __name__ == "__main__":
    main()
