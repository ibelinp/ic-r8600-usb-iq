# Firmware — you supply this

This folder is where the FX2 firmware sequence, **`spt_seq.json`**, goes. It is
**not included in this repo** — it's Icom's copyrighted firmware, so you produce
it yourself. All the code here looks for `firmware/spt_seq.json`.

## What it is

`spt_seq.json` is the sequence of EZ-USB RAM writes that turns the IC-R8600's
[I/Q OUT] FX2 chip from its firmware-less loader personality (PID `0x0022`) into
the streamable personality (PID `0x0023`). Each record is one vendor control
transfer (`bmRequestType=0x40`, `bRequest=0xA0`):

```json
[ {"wValue": 58880, "data": "01"},        // 0xE600 <- 0x01  (hold 8051 in reset)
  {"wValue": 0,     "data": "0207f3ff…"},  // 0x0000 <- code
  …
  {"wValue": 58880, "data": "00"} ]        // 0xE600 <- 0x00  (release → re-enumerate)
```

These are the exact bytes Icom's own Windows driver uploads to the chip on every
connect (the FX2 has no ROM firmware, so a host must soft-load it each time).
Nothing on the radio is modified — a standard EZ-USB soft firmware load into
volatile RAM. **The firmware is Icom's copyrighted work; all rights reserved by
Icom. Not affiliated with Icom.**

## Heads-up: it's not a loose file download

Icom distributes this as the **"USB I/Q Package for HDSDR" — a Windows installer**
(it drops `ExtIO_ICR8600.dll` + a WinUSB driver). The firmware lives in a **binary
Cypress "CSPT" script** (`IC-R8600_usb_iq.spt`) that Icom's driver `cyusb3.sys`
auto-runs when the [I/Q OUT] port enumerates as `0x0022`. Get it one of two ways:

## Method A — grab the CSPT file (easiest)

1. On a **Windows** PC, install Icom's *USB I/Q Package for HDSDR* (firmware v1.01
   works). Make sure the [I/Q OUT] port shows up / works in HDSDR at least once.
2. The installer places the Cypress script here:
   ```
   C:\Windows\System32\IC-R8600\IC-R8600_usb_iq.spt
   ```
   Copy that file off the machine.
3. Convert it (it's **binary**, not text — `spt_to_json.py` parses the CSPT format):
   ```bash
   python3 ../tools/spt_to_json.py IC-R8600_usb_iq.spt > spt_seq.json
   ```

That's it — `spt_to_json.py` was verified to reproduce the exact 39-transfer
sequence from this file.

## Method B — USB capture (fallback, packaging-independent)

If you can't get the file, capture what the driver sends:

1. On Windows with Icom's package installed, run [Wireshark](https://www.wireshark.org/)
   with **USBPcap**, start capturing, then **unplug/re-plug** the [I/Q OUT] port to
   catch the `0x0022` enumeration + firmware download.
2. Filter to the firmware writes (`usb.setup.bRequest == 0xa0`; they're
   `bmRequestType == 0x40`) — ~39 control transfers. `tshark` can export them
   (field names vary by version — adjust if needed):
   ```bash
   tshark -r capture.pcapng -Y 'usb.setup.bRequest==0xa0' \
          -T fields -e usb.setup.wValue -e usb.capdata \
   | awk 'BEGIN{print"["} {gsub(/:/,"",$2);
           printf "%s{\"wValue\": %d, \"data\": \"%s\"}",(NR>1?",\n":""),strtonum($1),$2}
          END{print"\n]"}' > spt_seq.json
   ```

---

Either way you end up with `firmware/spt_seq.json` and everything else in this repo
just works.
