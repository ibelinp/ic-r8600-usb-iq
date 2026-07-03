#!/usr/bin/env python3
"""
spt_to_json.py — convert Icom's IC-R8600_usb_iq.spt (a BINARY Cypress "CSPT"
firmware script) into the flat spt_seq.json this repo uses.

    python3 spt_to_json.py IC-R8600_usb_iq.spt > ../firmware/spt_seq.json

The .spt is NOT text/XML — it's a binary file starting with the ASCII magic
"CSPT". Each record is a 32-byte header followed by a payload, describing one
EZ-USB "write to RAM" vendor control transfer (bmRequestType 0x40, bRequest 0xA0).
Header layout (offsets, little-endian) inferred from the real file:
    0  : 'CSPT'
    12 : dword, high byte = bmRequestType (0x40)
    16 : byte  bRequest (0xA0)
    18 : word  wValue  (target RAM address)
    20 : dword wIndex
    28 : dword payload length
Output: a JSON array of {"wValue": <int>, "data": "<hex>"} — the loaders here
implicitly use bmRequestType=0x40, bRequest=0xA0, wIndex=0.
"""
import struct, json, sys

def main():
    if len(sys.argv) < 2:
        sys.exit("usage: spt_to_json.py IC-R8600_usb_iq.spt > spt_seq.json")
    data = open(sys.argv[1], "rb").read()
    if data[:4] != b"CSPT":
        sys.exit("not a CSPT binary .spt (no 'CSPT' magic). This is the binary "
                 "firmware script, not text — see firmware/README.md.")
    recs, off = [], 0
    while off < len(data):
        if data[off:off+4] != b"CSPT":
            sys.stderr.write(f"stop: no CSPT magic at offset {off}\n"); break
        hdr = data[off:off+32]
        rt = struct.unpack_from("<I", hdr, 12)[0]
        bmRequestType = (rt >> 24) & 0xFF
        bRequest = hdr[16]
        wValue = struct.unpack_from("<H", hdr, 18)[0]
        plen = struct.unpack_from("<I", hdr, 28)[0]
        payload = data[off+32:off+32+plen]
        if bmRequestType != 0x40 or bRequest != 0xA0:
            sys.stderr.write(f"warning: record {len(recs)} is bmRT=0x{bmRequestType:02X} "
                             f"bReq=0x{bRequest:02X} (expected 0x40/0xA0)\n")
        recs.append({"wValue": wValue, "data": payload.hex()})
        off += 32 + plen
    if not recs:
        sys.exit("no records parsed")
    sys.stderr.write(f"parsed {len(recs)} records; "
                     f"first wValue=0x{recs[0]['wValue']:04X} data={recs[0]['data']}, "
                     f"last wValue=0x{recs[-1]['wValue']:04X} data={recs[-1]['data']}\n")
    json.dump(recs, sys.stdout, separators=(", ", ": "))
    sys.stdout.write("\n")

if __name__ == "__main__":
    main()
