# ic-r8600-usb-iq

**Native USB I/Q streaming from the Icom IC-R8600 on Linux & macOS — up to 5.12 MS/s, no Windows driver.**

The IC-R8600 has a dedicated **USB [I/Q OUT] port** that streams raw 16-bit I/Q at
up to 5.12 MS/s. Until now that port only worked on **Windows** (Icom's ExtIO for
HDSDR, SDR Console). The LAN interface works cross-platform (wfview, SDR-Control)
but that's a different, lower-rate path. This repo documents the **real USB I/Q
port** and how to drive it directly with **libusb** (Linux, and also macOS/Windows)
or **IOUSBHost** (macOS-native), so you can build a SoapySDR module, a GNU Radio
source, or your own app.

It was reverse-engineered from scratch and first made to work on macOS; this repo
exists so anyone can do the same anywhere.

> **Interop only.** Nothing here modifies or flashes the radio. Provided as-is, no
> warranty. Not affiliated with Icom.

---

## Status

| Platform | USB I/Q OUT port | How |
|----------|------------------|-----|
| Windows  | ✅ (Icom)        | Icom ExtIO / SDR Console |
| **macOS**| ✅               | IOUSBHost (native) or libusb (this repo) |
| **Linux**| ✅               | libusb (reference in `examples/linux/`, hardware-verified) |

Verified against a real IC-R8600: sustained **5.12 MS/s** with zero drops on
Apple Silicon (native IOUSBHost), and the **libusb** reference streams clean,
correctly-aligned I/Q with markers stripped and zero realignments.

---

## Repo layout

```
ic-r8600-usb-iq/
├── README.md                 ← you are here (the full guide)
├── firmware/                  ← where spt_seq.json goes (you generate it — NOT included)
├── tools/spt_to_json.py       ← convert Icom's binary .spt → spt_seq.json
├── examples/python/           ← pyusb reference (easiest — load + stream smoke-test)
├── examples/macos/            ← native macOS reference (Swift, IOUSBHost)
│   ├── loader.swift            ·  Phase 1: firmware download
│   └── astream.swift           ·  Phase 2–5: async 5.12 MS/s streamer
└── examples/linux/            ← libusb reference (C)
    └── r8600_iq.c
```

### A note on the firmware (you supply it)

The FX2 firmware, `firmware/spt_seq.json`, is **Icom's copyrighted code** and is
**not included in this repo.** You produce it yourself from what you're licensed to
use. Icom ships it inside a **Windows installer** (the *USB I/Q Package for HDSDR*),
as a **binary Cypress `.spt` script** run by their `cyusb3.sys` driver. Full steps
in [`firmware/README.md`](firmware/README.md):

- **Grab the file (easiest):** install Icom's package on Windows; the script lands
  at `C:\Windows\System32\IC-R8600\IC-R8600_usb_iq.spt`. Copy it off and run
  `python3 tools/spt_to_json.py IC-R8600_usb_iq.spt > firmware/spt_seq.json`
  (verified to reproduce the exact sequence). **or**
- **USB capture (fallback):** capture the `0x0022` enumeration on Windows
  (Wireshark + USBPcap), filter `usb.setup.bRequest==0xa0`, export `wValue` + data
  — a `tshark` one-liner in `firmware/README.md` does it.

Nothing on the radio is modified — this is the standard EZ-USB *soft* firmware
load into volatile RAM, identical to what Windows does on every plug-in.

---

## Quick start

```bash
# 0. produce the firmware once → firmware/spt_seq.json   (see firmware/README.md,
#    e.g. copy C:\Windows\System32\IC-R8600\IC-R8600_usb_iq.spt off a Windows box:)
python3 tools/spt_to_json.py IC-R8600_usb_iq.spt > firmware/spt_seq.json
```

**Easiest — Python (Linux/macOS, pyusb):**
```bash
pip3 install pyusb
python3 examples/python/icr8600_load.py     # 0x0022 → 0x0023 (firmware download)
python3 examples/python/icr8600_stream.py   # configure + read + print I/Q samples
```

**macOS native (Swift, IOUSBHost):**
```bash
swiftc examples/macos/loader.swift  -o loader  -framework IOUSBHost -framework IOKit
./loader firmware/spt_seq.json
swiftc examples/macos/astream.swift -o astream -framework IOUSBHost -framework IOKit
./astream 5.12M          # 240k | 480k | 960k | 1.92M | 3.84M | 5.12M
```

**Linux full-rate (C, libusb):** `examples/linux/` — streams aligned I/Q to stdout.

Linux: see `examples/linux/` (libusb). The five phases below are the full protocol.

---

## The one-paragraph mental model

The [I/Q OUT] port is a **Cypress EZ-USB FX2LP** with *no firmware in ROM*. On a
fresh connect it appears as **VID `0x0C26` / PID `0x0022`** — a firmware-less
"loader" with dead bulk endpoints. You **download firmware into its RAM** (~39
vendor control transfers). The chip **re-enumerates as PID `0x0023`** — a
WinUSB-style device with live bulk endpoints — which you stream from. The firmware
is in **volatile RAM**: every reconnect/power-cycle reverts it to `0x0022`, so you
re-load on every connect.

```
                 fresh connect
IC-R8600 [I/Q OUT] ───────────►  VID 0x0C26 / PID 0x0022  (FX2 loader, no endpoints)
                                        │
                    ~39 EZ-USB RAM writes (bRequest 0xA0)  +  release CPU reset
                                        │
                                        ▼  (device drops off bus, re-enumerates)
                                 VID 0x0C26 / PID 0x0023  (streaming: bulk 0x02/0x86/0x88)
                                        │
                        CI-V setup  →  I/Q ON  →  bulk-IN stream on 0x86
```

---

## Phase 1 — download the firmware (control transfers)

Open the `0x0022` device and replay every record from `spt_seq.json` as a vendor
host-to-device control transfer:

| field         | value                          |
|---------------|--------------------------------|
| bmRequestType | `0x40` (vendor, host→device)   |
| bRequest      | `0xA0` (EZ-USB "firmware load") |
| wValue        | RAM address (from the record)  |
| wIndex        | `0`                            |
| data          | the record's payload bytes     |

The first record is `0xE600 <- 0x01` (hold the 8051 in reset); the last is
`0xE600 <- 0x00` (release reset → the device boots the firmware, drops off the bus,
and re-enumerates as `0x0023`). **A USB error on that final transfer is expected**
— ignore it. Then poll for `0x0023` (up to ~5 s). If `0x0023` is already present,
skip Phase 1.

```c
// libusb
for (each record r) {
    libusb_control_transfer(h, 0x40, 0xA0, r.wValue, 0x0000, r.data, r.len, 2000);
    usleep(3000);
}
```

---

## Phase 2 — open the streaming device (PID 0x0023)

**1 configuration, interface 0, single alt-setting 0**, three **bulk** endpoints:

| endpoint | dir | purpose               |
|----------|-----|-----------------------|
| `0x02`   | OUT | CI-V control commands |
| `0x88`   | IN  | CI-V command ACKs     |
| `0x86`   | IN  | I/Q data stream       |

```c
libusb_set_configuration(h, 1);
libusb_claim_interface(h, 0);
```

---

## Phase 3 — CI-V control (over bulk)

Icom **CI-V**, framed and sent over bulk OUT `0x02`; read one ACK from bulk IN
`0x88` before the next command.

**Frame:** `FE FE 96 E0 <payload…> FD`, and **append one `FF` if the total length
is odd**. `0x96` = R8600 CI-V address, `0xE0` = controller. ACK ends `…FB FD` (OK)
or `…FA FD` (NG).

**Startup sequence** (order matters — captured against HDSDR):

```
1A 13 01 00                 # I/Q output OFF (defensive cleanup)
1A 13 00 01                 # enter I/Q mode
05 <5 bytes>                # set frequency (LE BCD)
11 00                       # attenuator off  (or 10/20/30 dB → 0x10/0x20/0x30)
12 00                       # antenna 1
14 02 02 55                 # RF GAIN = MAX  *** or the stream is ALL ZEROS ***
16 02 01                    # preamp on  (00 = off)
16 65 00                    # IP+ off
1A 13 02 01                 # HDSDR sends this right before ON — replicate it
1A 13 01 01 00 <rate>       # I/Q output ON  (00 = 16-bit ; rate byte below)
```

**Rate codes:** `01`=5.12 MHz, `02`=3.84, `03`=1.92, `04`=960 kHz, `05`=480,
`06`=240. (5.12 MHz + 24-bit is invalid; use 16-bit.)

**Frequency BCD** (`05`, 5 LE bytes): `10Hz|1Hz, 1kHz|100Hz, 100kHz|10kHz,
10MHz|1MHz, 1GHz|100MHz`. **RF gain** (`14 02 <hi> <lo>`) is 0..255 as 3-digit BCD
(`255 = 02 55`). Frequency and RF gain change live; rate/depth need OFF→ON.
**Shutdown:** `1A 13 01 00` then `1A 13 00 00`.

---

## Phase 4 — I/Q data format (and the part everyone gets wrong)

Per Icom's *"16-bit long I/Q data"* spec, bulk-IN on `0x86` is:

- **little-endian interleaved `int16` I, Q, I, Q …**
- valid range **`0x8001 … 0x7FFF`** — **`0x8000` never occurs in real data**.
- a **4-byte sync marker `00 80 00 80`** (two `0x8000`) is inserted periodically
  and is **always immediately followed by an `I` sample.** Interval (in pairs):
  240k→512, 480k→1024, 960k→2048, 1.92M→4096, 3.84M→8192, 5.12M→10923.
- expect a small DC spike at 0 Hz (direct-conversion). Tune off-center for narrow
  signals.

### Getting I/Q alignment right — the hard part

Two independent bugs give a **mirror image** (spectrum flipped, or a signal on both
sides). Both are subtle and intermittent:

**1. Lock I/Q phase to the sync marker, continuously.** Don't assume the first byte
is `I` — the stream can start on `Q` and can drift mid-session. Since `0x8000` only
appears in the marker and the marker is always followed by `I`, use it as ground
truth on **every** marker:

```
strip every 0x8000 sample (that removes the 4-byte markers; they come in pairs)
maintain an I/Q phase (0 = next output is I, 1 = Q)
at each marker the next real sample MUST be I:
   if your phase says Q → you drifted → drop ONE sample to re-lock.
```

**2. Hand your consumer complete pairs only.** A USB read can end mid-pair. If you
forward an odd count, a reader that treats "even index = I" reads `Q` as `I` →
mirror. Hold back a lone trailing sample and prepend it to the next block so every
hand-off is an even count.

Do both and the image is rock-solid across restarts. (This was most of the
troubleshooting; it isn't in any Icom doc.)

---

## Phase 5 — transport (must be async above ~1 MS/s)

A synchronous read loop drops data above ~1 MS/s. Use the **async API**: keep N
large transfers in flight, re-submit each from its own completion callback.

```c
#define NBUF 16
#define BUFSZ (256*1024)   // ~12 ms at 5.12 MS/s; use smaller (time-sliced) at low rates

void cb(struct libusb_transfer *t) {
    if (t->status == LIBUSB_TRANSFER_COMPLETED && t->actual_length > 0)
        process_iq(t->buffer, t->actual_length);   // strip markers + align (Phase 4)
    if (!stopping) libusb_submit_transfer(t);
}
```

Size each transfer to a roughly constant **~10–12 ms time slice** rather than a
fixed byte count, so low rates deliver smoothly instead of one big lump. On stop,
send I/Q OFF then **cancel the in-flight transfers** (`libusb_cancel_transfer`) —
otherwise the stop hangs for a second while posted reads time out.

---

## Gotchas checklist

1. **RF gain MAX (`14 02 02 55`) at startup, or all zeros.** #1 "it runs but no signal."
2. **Firmware is volatile — re-download on every reconnect.**
3. **Strip the `00 80 00 80` markers** or you get periodic `0x8000` spikes.
4. **Lock + continuously re-lock to the marker, and forward whole pairs** — or intermittent mirror images.
5. **Async transport above ~1 MS/s.**
6. **Cancel in-flight reads on stop** for a snappy shutdown.
7. Use the I/Q-OUT port; **no USB hub** (per Icom).
8. macOS/IOUSBHost only: read into a real, filled buffer — a `NSMutableData(bytesNoCopy:)` wrapper is not filled by the kernel.

---

## Sample-rate table

| code | rate | marker every (pairs) | ~bytes/s (16-bit) |
|------|------|----------------------|-------------------|
| `06` | 240 kS/s  | 512   | ~0.96 MB/s |
| `05` | 480 kS/s  | 1024  | ~1.9 MB/s  |
| `04` | 960 kS/s  | 2048  | ~3.8 MB/s  |
| `03` | 1.92 MS/s | 4096  | ~7.7 MB/s  |
| `02` | 3.84 MS/s | 8192  | ~15.4 MB/s |
| `01` | 5.12 MS/s | 10923 | ~20.5 MB/s |

(ADS-B at 1090 MHz: use ≥ ~2 MS/s, i.e. 3.84 or 5.12; 1.92 and below are
Nyquist-marginal for the 2 Mchip/s waveform.)

---

## Credits & license

Reverse-engineered from scratch and first implemented on macOS.
The code and docs in this repo are MIT-licensed (see `LICENSE`). The firmware you
supply (`firmware/spt_seq.json`) is **Icom's**, is not part of this repo, and is
not covered by that license — see the firmware note above. This describes interoperability with a device you own; no
radio firmware is modified. No warranty. Not affiliated with Icom.
