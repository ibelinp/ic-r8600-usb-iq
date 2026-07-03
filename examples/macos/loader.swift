import Foundation
import IOKit
import IOUSBHost

// Native macOS Cypress FX2 firmware loader for the IC-R8600 [I/Q OUT] port.
// Replays Icom's IC-R8600_usb_iq.spt (the ~39 vendor 0x40/0xA0 EZ-USB RAM writes)
// to the loader device (VID 0x0C26 / PID 0x0022). The final CPUCS release makes
// the device re-enumerate as PID 0x0023 (the streaming personality with live
// bulk endpoints).
//
// Build: swiftc loader.swift -o loader -framework IOUSBHost -framework IOKit
// Run:   ./loader [path/to/spt_seq.json]      (default: ./spt_seq.json)

let VID = 0x0C26
let PID_LOADER = 0x0022
let PID_STREAM = 0x0023

func propInt(_ s: io_service_t, _ k: String) -> Int? {
    guard let cf = IORegistryEntryCreateCFProperty(s, k as CFString, kCFAllocatorDefault, 0) else { return nil }
    return (cf.takeRetainedValue() as? NSNumber)?.intValue
}
func findDevice(pid: Int) -> io_service_t {
    var it: io_iterator_t = 0
    IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOUSBHostDevice"), &it)
    var chosen: io_service_t = 0
    while case let s = IOIteratorNext(it), s != 0 {
        if propInt(s, "idVendor") == VID, propInt(s, "idProduct") == pid, chosen == 0 { chosen = s }
        else { IOObjectRelease(s) }
    }
    IOObjectRelease(it)
    return chosen
}

struct Rec: Decodable { let wValue: Int; let data: String }
func bytes(_ hex: String) -> [UInt8] {
    var out = [UInt8](); var i = hex.startIndex
    while i < hex.endIndex {
        let j = hex.index(i, offsetBy: 2)
        out.append(UInt8(hex[i..<j], radix: 16)!); i = j
    }
    return out
}

// Load the firmware sequence (obtain spt_seq.json via ../../tools/spt_to_json.py).
let seqPath = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "spt_seq.json"
guard let seqData = try? Data(contentsOf: URL(fileURLWithPath: seqPath)),
      let seq = try? JSONDecoder().decode([Rec].self, from: seqData) else {
    print("Could not read/parse '\(seqPath)'. Pass the path to spt_seq.json as arg 1.")
    exit(2)
}
print("Loaded \(seq.count) firmware records (\(seq.reduce(0){$0+bytes($1.data).count}) bytes)")

let svc = findDevice(pid: PID_LOADER)
guard svc != 0 else {
    if findDevice(pid: PID_STREAM) != 0 { print("Device is ALREADY in streaming mode (PID 0x0023)."); exit(0) }
    print("Loader device (PID 0x0022) not found."); exit(1)
}

let dev = try IOUSBHostDevice(__ioService: svc, options: [], queue: nil, interestHandler: nil)
print("Opened loader device (PID 0x0022). Downloading firmware …")

var sent = 0
for (i, r) in seq.enumerated() {
    let payload = bytes(r.data)
    let req = IOUSBDeviceRequest(bmRequestType: 0x40, bRequest: 0xA0,
                                 wValue: UInt16(r.wValue), wIndex: 0, wLength: UInt16(payload.count))
    let d = NSMutableData(bytes: payload, length: payload.count)
    var got: UInt = 0
    do {
        try dev.__send(req, data: d, bytesTransferred: &got, completionTimeout: 2.0)
        sent += 1
    } catch {
        // The final CPUCS-release transfer often drops as the device re-enumerates.
        print("  record \(i) (wValue 0x\(String(r.wValue, radix: 16))) -> \(error.localizedDescription)  (may be the re-enumeration point)")
    }
    usleep(3000)
}
print("Sent \(sent)/\(seq.count) transfers. Waiting for re-enumeration to PID 0x0023 …")

for _ in 0..<40 {
    usleep(250_000)
    if findDevice(pid: PID_STREAM) != 0 {
        print("Device re-enumerated as PID 0x0023 — streaming personality is LIVE.")
        exit(0)
    }
}
print("Did not see PID 0x0023 within 10s.")
print("  PID 0x0022 present: \(findDevice(pid: PID_LOADER) != 0)")
print("  PID 0x0023 present: \(findDevice(pid: PID_STREAM) != 0)")
