# macOS reference (Swift, IOUSBHost)

The proven native-macOS path — no libusb, no kext, no special entitlement.

## Build & run

```bash
# Phase 1 — download firmware (0x0022 → 0x0023)
swiftc loader.swift  -o loader  -framework IOUSBHost -framework IOKit
./loader ../../firmware/spt_seq.json

# Phase 2–5 — async streaming throughput test
swiftc astream.swift -o astream -framework IOUSBHost -framework IOKit
./astream 5.12M      # 240k | 480k | 960k | 1.92M | 3.84M | 5.12M
```

`astream` prints sustained sample rate vs nominal and the sync-marker count. On an
M-series Mac it holds the full 5.12 MS/s (~20.5 MB/s) with zero drops.

## Notes

- `loader.swift` replays the firmware records; the final `0xE600<-00` transfer
  errors as the device re-enumerates — that's expected.
- `astream.swift` shows the async engine: an `IOUSBHostInterface` created with a
  dedicated `DispatchQueue`, N buffers kept in flight via `enqueueIORequest`, each
  re-enqueued from its own completion handler. That's what sustains full rate.
- For a real app you also want the **I/Q alignment** (marker lock + whole-pair
  hand-off) from the top-level README's Phase 4 — `astream` just counts markers,
  it doesn't align/emit samples.
- Gotcha: read into a real `NSMutableData(length:)`. A `NSMutableData(bytesNoCopy:)`
  wrapper is **not** filled by the kernel — you'll parse a zero buffer.
