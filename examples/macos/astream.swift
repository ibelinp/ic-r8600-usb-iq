import Foundation
import IOKit
import IOUSBHost

// Async multi-buffer I/Q throughput test for the IC-R8600 (PID 0x0023).
// Keeps N enqueueIORequest buffers in flight on the interface's dispatch queue and
// measures sustained sample rate vs nominal. usage: ./astream [240k|480k|960k|1.92M|3.84M|5.12M]

let VID = 0x0C26, PID = 0x0023
let rateTable: [String:(UInt8,Double)] = ["240k":(0x06,240_000),"480k":(0x05,480_000),
    "960k":(0x04,960_000),"1.92M":(0x03,1_920_000),"3.84M":(0x02,3_840_000),"5.12M":(0x01,5_120_000)]
let rateArg = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "5.12M"
guard let (rateCode, RATE_HZ) = rateTable[rateArg] else { print("bad rate"); exit(2) }
let NBUF = 16, BUFSIZE = 262144, runSeconds = 6.0
print("=== ASYNC \(rateArg) (\(Int(RATE_HZ)) Hz) 16-bit, \(NBUF)×\(BUFSIZE/1024)KB in flight ===")

func propInt(_ s: io_service_t, _ k: String) -> Int? {
    guard let cf = IORegistryEntryCreateCFProperty(s, k as CFString, kCFAllocatorDefault, 0) else { return nil }
    return (cf.takeRetainedValue() as? NSNumber)?.intValue
}
func findSvc(_ cls: String, _ iface: Bool) -> io_service_t {
    var it: io_iterator_t = 0
    IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching(cls), &it)
    var c: io_service_t = 0
    while case let s = IOIteratorNext(it), s != 0 {
        let ok = propInt(s,"idVendor")==VID && propInt(s,"idProduct")==PID && (!iface || propInt(s,"bInterfaceNumber")==0)
        if ok, c==0 { c=s } else { IOObjectRelease(s) }
    }
    IOObjectRelease(it); return c
}
func frame(_ p: [UInt8]) -> [UInt8] { var f:[UInt8]=[0xFE,0xFE,0x96,0xE0]; f+=p; f.append(0xFD); if f.count%2 != 0 {f.append(0xFF)}; return f }
func freqBCD(_ hz: UInt64) -> [UInt8] { var d=[UInt8](repeating:0,count:10); var v=hz; for i in 0..<10 {d[i]=UInt8(v%10); v/=10}; return (0..<5).map{(d[$0*2+1]<<4)|d[$0*2]} }

// Async reader: N buffers cycling through the pipe; counters live on `queue`.
final class AsyncReader {
    let pipe: IOUSBHostPipe, queue: DispatchQueue
    var buffers: [NSMutableData]
    var totalBytes = 0, syncCount = 0, completions = 0, stopping = false
    init(_ pipe: IOUSBHostPipe, _ queue: DispatchQueue, nbuf: Int, size: Int) {
        self.pipe = pipe; self.queue = queue
        buffers = (0..<nbuf).map { _ in NSMutableData(length: size)! }
    }
    func start() { queue.async { for b in self.buffers { self.enqueue(b) } } }
    func enqueue(_ data: NSMutableData) {
        data.length = BUFSIZE
        do {
            try pipe.enqueueIORequest(with: data, completionTimeout: 3.0) { [weak self] (status: IOReturn, bytes: Int) in
                guard let self = self else { return }
                if bytes > 0 { self.process(data, bytes) }
                if !self.stopping { self.enqueue(data) }
            }
        } catch { print("enqueue failed: \(error.localizedDescription)") }
    }
    func process(_ data: NSMutableData, _ n: Int) {
        completions += 1; totalBytes += n
        let p = data.bytes.assumingMemoryBound(to: UInt8.self)
        var i = 0
        while i + 3 < n {                 // count sync markers 00 80 00 80 (data-integrity check)
            if p[i]==0 && p[i+1]==0x80 && p[i+2]==0 && p[i+3]==0x80 { syncCount += 1; i += 4 } else { i += 2 }
        }
    }
    func snap() -> (Int,Int,Int) { queue.sync { (totalBytes, syncCount, completions) } }
    func stop() { queue.sync { stopping = true } }
}

do {
    let devSvc = findSvc("IOUSBHostDevice", false)
    guard devSvc != 0 else { print("PID 0x0023 not found — run loader first."); exit(1) }
    let dev = try IOUSBHostDevice(__ioService: devSvc, options: [], queue: nil, interestHandler: nil)
    try dev.__configure(withValue: 1, matchInterfaces: true)

    let ioQueue = DispatchQueue(label: "iq-completions")
    var ifSvc: io_service_t = 0
    for _ in 0..<60 { ifSvc=findSvc("IOUSBHostInterface", true); if ifSvc != 0 {break}; usleep(50_000) }
    guard ifSvc != 0 else { print("iface nub not found"); exit(1) }
    let iface = try IOUSBHostInterface(__ioService: ifSvc, options: [], queue: ioQueue, interestHandler: nil)
    try iface.selectAlternateSetting(0)
    let outPipe = try iface.copyPipe(withAddress: 0x02)
    let ackPipe = try iface.copyPipe(withAddress: 0x88)
    let iqPipe  = try iface.copyPipe(withAddress: 0x86)

    func cmd(_ label: String, _ payload: [UInt8]) {
        let f = frame(payload); let out = NSMutableData(bytes:f,length:f.count); var s:UInt=0
        _ = try? outPipe.__sendIORequest(with:out,bytesTransferred:&s,completionTimeout:1.5)
        let ack=NSMutableData(length:64)!; var g:UInt=0
        _ = try? ackPipe.__sendIORequest(with:ack,bytesTransferred:&g,completionTimeout:1.5)
    }
    print("Startup …")
    cmd("off",[0x1A,0x13,0x01,0x00]); cmd("mode",[0x1A,0x13,0x00,0x01])
    cmd("freq",[0x05]+freqBCD(7_100_000)); cmd("atten",[0x11,0x00]); cmd("ant",[0x12,0x00])
    cmd("gain",[0x14,0x02,0x02,0x55]); cmd("preamp",[0x16,0x02,0x01]); cmd("ipplus",[0x16,0x65,0x00])
    cmd("pre",[0x1A,0x13,0x02,0x01]); cmd("ON",[0x1A,0x13,0x01,0x01,0x00,rateCode])

    let reader = AsyncReader(iqPipe, ioQueue, nbuf: NBUF, size: BUFSIZE)
    let t0 = Date(); reader.start()
    print("Streaming \(Int(runSeconds))s …\n")
    var last = (0,0,0); var lastT = Date()
    for _ in 0..<Int(runSeconds) {
        Thread.sleep(forTimeInterval: 1.0)
        let s = reader.snap(); let dt = Date().timeIntervalSince(lastT); lastT = Date()
        let mbps = Double(s.0 - last.0)/1e6/dt
        let fs = Double(s.0 - last.0)/4.0/dt
        print(String(format:"fs≈%9.0f Hz (%.1f%%)  %.2f MB/s  completions=%d  syncs=%d",
                     fs, fs/RATE_HZ*100, mbps, s.2-last.2, s.1-last.1))
        last = s
    }
    reader.stop()
    let s = reader.snap(); let elapsed = Date().timeIntervalSince(t0)
    print(String(format:"\nTOTAL: %.1f MB in %.1fs = %.2f MB/s  → %.1f%% of nominal",
                 Double(s.0)/1e6, elapsed, Double(s.0)/1e6/elapsed, (Double(s.0)/4.0/elapsed)/RATE_HZ*100))
    cmd("off",[0x1A,0x13,0x01,0x00]); cmd("exit",[0x1A,0x13,0x00,0x00])
    print("Done.")
} catch { print("ERROR: \(error)") }
