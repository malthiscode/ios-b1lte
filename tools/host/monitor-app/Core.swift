// The tests' results, kept in Documents, and the readings of the system. Nothing here draws.
import Foundation
import UIKit

let consolePrefix = "S10MON"   // the computer looks for it in the USB console

enum Status: String, Codable {
    case pass, fail, unsupported, measured, waiting, running
    var word: String {
        switch self {
        case .pass: "réussi"
        case .fail: "échec"
        case .unsupported: "non pris en charge"
        case .measured: "mesuré"        // a number, not a verdict
        case .waiting: "en attente"     // the rest needs a restart or a person
        case .running: "en cours"
        }
    }
}

/// A picture of a test: size x size RGBA bytes. In an expected one, alpha 0 means "not checked".
struct Picture {
    var size: Int
    var bytes: [UInt8]

    /// The pixels farther than `tolerance` from `expected` in one channel, and how many were looked at.
    func differences(from expected: Picture, tolerance: Int) -> (bad: Int, checked: Int) {
        guard size == expected.size, bytes.count == expected.bytes.count else { return (Int.max, 0) }
        var bad = 0, checked = 0
        for p in stride(from: 0, to: bytes.count, by: 4) where expected.bytes[p + 3] != 0 {
            checked += 1
            if (0..<4).contains(where: { abs(Int(bytes[p + $0]) - Int(expected.bytes[p + $0])) > tolerance }) { bad += 1 }
        }
        return (bad, checked)
    }

    var image: UIImage? {
        var opaque = bytes
        for p in stride(from: 3, to: opaque.count, by: 4) { opaque[p] = 255 }
        guard let data = CGDataProvider(data: Data(opaque) as CFData),
              let cg = CGImage(width: size, height: size, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: size * 4,
                               space: CGColorSpaceCreateDeviceRGB(),
                               bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
                               provider: data, decode: nil, shouldInterpolate: false, intent: .defaultIntent) else { return nil }
        return UIImage(cgImage: cg)
    }
}

struct Outcome {
    var status: Status
    var detail: String
    var expected: Picture?
    var got: Picture?
    init(_ status: Status, _ detail: String, expected: Picture? = nil, got: Picture? = nil) {
        (self.status, self.detail, self.expected, self.got) = (status, detail, expected, got)
    }
}

struct Saved: Codable {
    var status: Status
    var detail: String
    var date: Date
}

struct Check: Identifiable {
    let id: String
    let title: String
    let group: Group
    /// What the person is asked afterwards; nil when the test answers by itself.
    var question: String?
    /// Needs a finger, an ear or an eye: left out of "Tout tester".
    var person = false
    /// True when running it now would show iOS's permission window: left out of "Tout tester" until it is answered.
    var wouldAsk: () async -> Bool = { false }
    let run: () async -> Outcome

    enum Group: String, CaseIterable { case gpu = "GPU", hardware = "Matériel", network = "Réseau", system = "Système" }
}

@MainActor
final class Results: ObservableObject {
    static let shared = Results()
    @Published private(set) var saved: [String: Saved] = [:]
    @Published private(set) var pictures: [String: (expected: Picture?, got: Picture?)] = [:]
    @Published private(set) var current: String?
    @Published private(set) var progress: String?
    /// A person's test waiting for "yes" or "no".
    @Published var asking: Check?
    let folder = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
    private var file: URL { folder.appendingPathComponent("resultats.json") }

    init() {
        if let data = try? Data(contentsOf: file), let old = try? JSONDecoder().decode([String: Saved].self, from: data) { saved = old }
        for (id, one) in saved where one.status == .running {   // written before the test, never replaced: the app died in it
            record(id, Outcome(.fail, "l'app s'est arrêtée pendant ce test"))
        }
    }

    func record(_ id: String, _ outcome: Outcome) {
        saved[id] = Saved(status: outcome.status, detail: outcome.detail, date: Date())
        if outcome.got != nil || outcome.expected != nil { pictures[id] = (outcome.expected, outcome.got) }
        if let data = try? JSONEncoder().encode(saved) { try? data.write(to: file, options: .atomic) }
        if outcome.status != .running { sys_console("\(consolePrefix) test \(line(id))") }
    }

    func line(_ id: String) -> String {
        guard let one = saved[id] else { return "\(id) | jamais lancé" }
        return "\(id) | \(one.status.word) | \(one.detail.replacingOccurrences(of: "\n", with: " ")) | \(one.date.formatted(.iso8601))"
    }

    func run(_ check: Check) async {
        guard current == nil else { return }
        current = check.id
        record(check.id, Outcome(.running, ""))
        let outcome = await check.run()
        record(check.id, outcome)
        current = nil
        if check.question != nil, outcome.status == .waiting { asking = check }
    }

    func answer(_ check: Check, _ yes: Bool) {
        let before = saved[check.id]?.detail ?? ""
        record(check.id, Outcome(yes ? .pass : .fail, before + (yes ? " ; confirmé par la personne" : " ; refusé par la personne")))
        asking = nil
    }

    func runAll(_ checks: [Check]) async {
        guard current == nil, progress == nil else { return }
        let mine = checks.filter { !$0.person }
        sys_console("\(consolePrefix) tout tester : \(mine.count) tests")
        for (i, check) in mine.enumerated() {
            progress = "\(i + 1) sur \(mine.count) : \(check.title)"
            if await check.wouldAsk() {
                sys_console("\(consolePrefix) test \(check.id) | non lancé | autorisation iOS à donner sur le téléphone")
            } else {
                await run(check)
            }
        }
        progress = nil
        sys_console("\(consolePrefix) tout tester : fini")
        _ = export()
    }

    /// The results as text, without any name, address or serial number.
    func export() -> URL? {
        var text = "S10 Monitor, \(Date().formatted(.iso8601))\niOS \(UIDevice.current.systemVersion), "
        text += "noyau \(sys_text("kern.osrelease", nil) ?? "?")\n\n"
        for check in allChecks { text += line(check.id) + "\n" }
        let url = folder.appendingPathComponent("S10-Monitor-resultats.txt")
        return (try? text.write(to: url, atomically: true, encoding: .utf8)) == nil ? nil : url
    }
}

// MARK: - The boot arguments and the driver's log, read as text

/// The arguments with every value that names the phone, its owner or a network taken out.
func safeBootArguments(_ line: String) -> String {
    let secret = ["identity", "serial", "udid", "ecid", "imei", "meid", "mac", "uuid", "uniqueid", "addr", "ssid", "pass", "psk", "key", "token", "secret"]
    return line.split(separator: " ").compactMap { word in
        let name = word.prefix { $0 != "=" }.lowercased()
        return secret.contains(where: name.contains) ? nil : String(word)
    }.joined(separator: " ")
}

/// What /private/var/local/mtl2.log says since backboardd last opened its device.
struct DriverLog {
    var compiled: [Int: Int] = [:]     // process: its count (it says it itself; it stops writing lines after 200)
    var times: [Double] = []           // ms
    var refused = 0, lost = 0, watchdog = 0
    var refusals: [String: Int] = [:]
    var memory: [Int: (name: String, megabytes: Double)] = [:]
    var devices: [Int: String] = [:]   // process: the device its driver opened, "Mali-G72 MP18 (mali-metal) in 16 ms"
    var compiles: Int { compiled.values.reduce(0, +) }

    mutating func read(_ line: Substring) {
        // MTL2[36 backboardd]: text
        guard line.hasPrefix("MTL2["), let end = line.firstIndex(of: "]") else { return }
        let who = line[line.index(line.startIndex, offsetBy: 5)..<end].split(separator: " ", maxSplits: 1)
        guard let pid = who.first.flatMap({ Int($0) }) else { return }
        let name = who.count > 1 ? String(who[1]) : "?", text = line[end...].dropFirst(3)
        if name == "backboardd", text.hasPrefix("opening device") {
            self = DriverLog()
        } else if text.hasPrefix("device ") {
            devices[pid] = text.dropFirst(7).components(separatedBy: " (cache ")[0]
        } else if text.contains(": B2L compiled ") {
            if let ms = number(in: text, before: " ms (") { times.append(ms) }
            if let n = number(in: text, before: " compiles, ") { compiled[pid] = max(compiled[pid] ?? 0, Int(n)) }
        } else if text.hasPrefix("native-metal: render pipeline ("), let r = text.range(of: " refused: ") {
            refused += 1
            refusals[String(text[..<r.lowerBound].dropFirst("native-metal: render pipeline ".count)), default: 0] += 1
        } else if text.hasPrefix("mali-metal: command buffer "), text.contains(" is lost") {
            lost += 1
        } else if text.hasPrefix("mali-metal: watchdog: the process exits") {
            watchdog += 1
        } else if text.hasPrefix("mali-metal: memory: "), let mb = number(in: text, before: " MiB)") {
            memory[pid] = (name, mb)
        }
    }

    private func number(in text: Substring, before mark: String) -> Double? {
        guard let r = text.range(of: mark) else { return nil }
        let digits = text[..<r.lowerBound].reversed().prefix { $0.isNumber || $0 == "." }
        return Double(String(digits.reversed()))
    }
}

/// Reads the log from where it stopped, so that a second costs only the new lines.
final class DriverLogReader {
    static let path = "/private/var/local/mtl2.log"
    private(set) var log = DriverLog()
    private(set) var problem: String? = "pas encore lu"
    private(set) var cut = false
    private var offset: UInt64 = 0, rest = Data()

    func update() {
        guard let file = FileHandle(forReadingAtPath: Self.path) else {
            problem = FileManager.default.fileExists(atPath: Self.path) ? "accès refusé" : "journal du pilote absent"
            return
        }
        defer { try? file.close() }
        guard let end = try? file.seekToEnd() else { problem = "lecture impossible"; return }
        if end < offset { offset = 0; rest = Data(); log = DriverLog() }
        // shortcut: only the last 32 MB of an old, big log; raise it when "au moins" shows too often
        if end - offset > 32 << 20 { offset = end - 32 << 20; cut = true; rest = Data() }
        problem = nil
        guard end > offset, (try? file.seek(toOffset: offset)) != nil else { return }
        while offset < end, let part = try? file.read(upToCount: 1 << 20), !part.isEmpty {
            offset += UInt64(part.count)
            rest.append(part)
            guard let last = rest.lastIndex(of: 10) else { continue }
            for line in String(decoding: rest[...last], as: UTF8.self).split(separator: "\n") { log.read(line) }
            rest = Data(rest[(last + 1)...])
        }
    }
}

/// The number of shaders in a pack file ("mmpack3\0", then five words of which the count is the fourth), or nil.
func packCount(_ path: String) -> Int? {
    guard let file = FileHandle(forReadingAtPath: path), let head = try? file.read(upToCount: 24), head.count == 24,
          head.prefix(7) == Data("mmpack3".utf8) else { return nil }
    return head.dropFirst(20).reversed().reduce(0) { $0 << 8 | Int($1) }
}

// MARK: - The monitor

/// A value of the screen: what the system said, or why there is none.
enum Reading {
    case value(String)
    case missing(String)
    init(_ value: String?, _ why: String) { self = value.map(Reading.value) ?? .missing(why) }
}

struct Core { var load: Double; var mhz: Double }
struct Process: Identifiable { let id: Int; let name: String; let percent: Double }

struct Snapshot {
    var cores: [Core] = []
    var memory: [String: NSNumber] = [:]
    var pressure = Reading.missing("pas encore lu")
    var framesPerSecond = Reading.missing("pas encore lu")
    var ownLoad = 0.0, ownMemory = 0.0
    var processes: [Process] = []
    var hiddenProcesses = 0
    var battery: [(String, Reading)] = []
    var temperatures: [(String, Reading)] = []
    var log = DriverLog(), logProblem: String?, logCut = false
    var pack: Int?, addedPack: Int?, cache: Int?
    var failedJobs: Int?
}

/// Everything read once a second, off the main thread, and only while a page shows it.
@MainActor
final class Monitor: ObservableObject {
    static let shared = Monitor()
    @Published private(set) var now = Snapshot()
    private let sampler = Sampler()
    private var watchers = 0
    private var task: Task<Void, Never>?

    func watch(_ on: Bool) {
        watchers += on ? 1 : -1
        if watchers > 0, task == nil {
            UIDevice.current.isBatteryMonitoringEnabled = true
            task = Task { [weak self] in
                while !Task.isCancelled {
                    guard let self else { return }
                    let device = UIDevice.current
                    if UIApplication.shared.applicationState != .background {
                        self.now = await self.sampler.read(level: device.batteryLevel, state: device.batteryState)
                    }
                    try? await Task.sleep(for: .seconds(1))
                }
            }
        } else if watchers == 0 {
            task?.cancel()
            task = nil
        }
    }
}

actor Sampler {
    private var ticks: [[NSNumber]] = [], processTimes: [Int: Double] = [:]
    private var own = 0.0, frames: Int?, then = Date.distantPast, processesThen = Date.distantPast, turn = 0
    private let reader = DriverLogReader()
    private var last = Snapshot()

    func read(level: Float, state: UIDevice.BatteryState) -> Snapshot {
        var s = last
        let time = Date(), span = time.timeIntervalSince(then), first = span > 60
        then = time

        let nowTicks = sys_cpu_ticks()
        if nowTicks.count == ticks.count {
            s.cores = zip(ticks, nowTicks).enumerated().map { i, pair in
                let d = zip(pair.0, pair.1).map { Double($1.uint32Value &- $0.uint32Value) }   // (32-bit counters: they wrap)
                let all = d.reduce(0, +)
                return Core(load: all > 0 ? 1 - d[2] / all : 0, mhz: sys_measure_mhz(Int32(i)))
            }
        }
        ticks = nowTicks
        s.memory = sys_memory()
        s.pressure = Reading(sys_number("kern.memorystatus_vm_pressure_level").map {
            [1: "normale", 2: "élevée", 4: "critique"][$0.intValue] ?? "niveau \($0)"
        }, "le système ne la donne pas à cette app")

        let cost = sys_own_cost()
        if let cpu = cost["cpu"]?.doubleValue {
            s.ownLoad = first ? 0 : (cpu - own) / span
            own = cpu
        }
        s.ownMemory = cost["memory"]?.doubleValue ?? 0

        let swaps = sys_number("kern.redwood.b2l_fb_swaps")?.intValue
        if let swaps, swaps > 0 {
            s.framesPerSecond = first || frames == nil ? .missing("première mesure en cours")
                : .value("\(Int((Double(swaps - frames!) / span).rounded())) par seconde")
        } else {
            s.framesPerSecond = .missing(swaps == nil ? "compteur absent de ce noyau" : "le compteur du noyau reste à zéro")
        }
        frames = swaps

        if turn % 3 == 0 { readProcesses(&s) }
        if turn % 5 == 0 { readSlow(&s, level: level, state: state) }
        turn += 1
        last = s
        return s
    }

    private func readProcesses(_ s: inout Snapshot) {
        let time = Date(), span = time.timeIntervalSince(processesThen)
        processesThen = time
        var times: [Int: Double] = [:], found: [Process] = []
        let all = sys_processes()
        for p in all {
            guard let pid = (p["pid"] as? NSNumber)?.intValue, let cpu = (p["cpu"] as? NSNumber)?.doubleValue else { continue }
            times[pid] = cpu
            if let before = processTimes[pid] { found.append(Process(id: pid, name: p["name"] as? String ?? "?", percent: (cpu - before) / span * 100)) }
        }
        s.hiddenProcesses = all.count - times.count
        s.processes = Array(found.sorted { $0.percent > $1.percent }.prefix(8))
        processTimes = times
    }

    private func readSlow(_ s: inout Snapshot, level: Float, state: UIDevice.BatteryState) {
        func hakios(_ name: String, _ unit: String, scale: Double = 1, digits: Int = 0) -> Reading {
            // (0 and -273: how the kernel's battery driver says "not known")
            guard let v = sys_number("kern.hakios.battery_\(name)")?.doubleValue else { return .missing("compteur absent de ce noyau") }
            if name != "current_ma", v <= (name == "temperature_c" ? -100 : 0) { return .missing("pas donné par la jauge") }
            return .value("\((v * scale).formatted(.number.precision(.fractionLength(digits)))) \(unit)")
        }
        let words: [UIDevice.BatteryState: String] = [.charging: "en charge", .full: "pleine", .unplugged: "débranchée"]
        s.battery = [
            ("Niveau", level < 0 ? .missing("iOS ne voit pas de batterie") : .value("\(Int((level * 100).rounded())) %")),
            ("État", Reading(words[state], "iOS ne le sait pas")),
            ("Courant", hakios("current_ma", "mA")),
            ("Tension", hakios("voltage_mv", "V", scale: 0.001, digits: 2)),
        ]
        let limits: [ProcessInfo.ThermalState: String] = [.nominal: "non", .fair: "un peu", .serious: "oui", .critical: "oui, au maximum"]
        let wanted = "le noyau ne le donne pas aux apps"
        s.temperatures = [
            ("Batterie", hakios("temperature_c", "°C")),
            ("Processeur", .missing(wanted)),
            ("Puce graphique", .missing(wanted)),
            ("Ralenti, d'après iOS", Reading(limits[ProcessInfo.processInfo.thermalState], "inconnu")),
            ("Ralenti, d'après le noyau", .missing(wanted)),
        ]
        reader.update()
        (s.log, s.logProblem, s.logCut) = (reader.log, reader.problem, reader.cut)
        s.failedJobs = sys_first_word("kern.hakios.mali_failures")?.intValue
        if turn % 15 == 0 {
            s.pack = packCount("/hakios/lib/HakiosMetal.bundle/mali-metal-cache.pack")
            s.addedPack = packCount("/private/var/local/shader-pack")
            s.cache = (try? FileManager.default.contentsOfDirectory(atPath: "/private/var/local/m2v-cache/u501/mali-metal"))?
                .filter { $0.hasSuffix(".bin") }.count
        }
    }
}

/// Runs what may block for seconds away from the interface.
func inBackground<T>(_ work: @escaping () -> T) async -> T {
    await withCheckedContinuation { c in DispatchQueue.global(qos: .userInitiated).async { c.resume(returning: work()) } }
}
