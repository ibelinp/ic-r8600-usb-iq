# Linux reference (libusb, C)

`r8600_iq.c` — a complete reference that loads the FX2 firmware, brings up the
streaming personality, sends the CI-V startup, and streams **16-bit little-endian
interleaved I/Q to stdout** (sync markers stripped, I/Q aligned). Portable libusb,
so it also builds/runs on macOS and Windows.

> **Verified end-to-end against a real IC-R8600** (via libusb on macOS; the libusb
> API is identical on Linux). Output confirmed: complete I/Q pairs, zero leftover
> `0x8000` markers, balanced non-zero I/Q, 0 realignments.

## Build

```bash
cc -O2 r8600_iq.c -o r8600_iq $(pkg-config --libs --cflags libusb-1.0)
```

(If `<libusb.h>` isn't found, change the include to `<libusb-1.0/libusb.h>` or fix
`-I` for your distro.)

## Run

```bash
# stream to a file
./r8600_iq -f 100000000 -r 5.12M -g 255 ../../firmware/spt_seq.json > iq.raw

# or pipe straight into your DSP / GNU Radio / a decoder
./r8600_iq -f 1090000000 -r 5.12M | your_adsb_decoder
```

Options: `-f <hz>` frequency, `-r <rate>` (`240k|480k|960k|1.92M|3.84M|5.12M`),
`-g <0..255>` RF gain (**keep it high — low gain = zeros**), `-p` disable preamp,
`-a` enable 10 dB attenuator. The firmware path is the last argument (defaults to
`../../firmware/spt_seq.json`); it's skipped automatically if the radio is already
in streaming mode.

Output is raw `int16` LE `I,Q,I,Q…` — e.g. read with
`numpy.fromfile('iq.raw', '<i2').reshape(-1,2)`.

## Permissions (udev)

Non-root access needs a udev rule. Create `/etc/udev/rules.d/60-icr8600.rules`:

```
SUBSYSTEM=="usb", ATTR{idVendor}=="0c26", ATTR{idProduct}=="0022", MODE="0666"
SUBSYSTEM=="usb", ATTR{idVendor}=="0c26", ATTR{idProduct}=="0023", MODE="0666"
```

Then `sudo udevadm control --reload-rules && sudo udevadm trigger`, and re-plug the
[I/Q OUT] port.

## Notes

- This uses the async libusb API (16 transfers in flight) and sustains full rate.
- The alignment (marker lock + whole-pair output) is in `handle_sample()` /
  `process_iq()` — see README Phase 4 for why it matters.
- To turn this into a **SoapySDR** source (CubicSDR / GQRX / SDR++), wrap the same
  firmware-load + CI-V + async-read logic in a Soapy module. That's the highest-
  leverage next step for the Linux SDR ecosystem — PRs welcome.
