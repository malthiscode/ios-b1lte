// S10 Monitor, first version: smoothness and the GPU's speed, on one page.
//   s10monitor://all      runs everything            s10monitor://ID   runs one test
//   launch arguments: -all, -snapshot FOLDER (pictures of the app itself), -selftest (the tests' own arithmetic), -quit,
//                     -nogpu (as if Metal gave no device)
// The results: Documents/mesures.json (the last run), mesures-DATE.json (each run), and "S10MON" lines on the console.
import SwiftUI

let allChecks = gpuChecks   // what Core.swift's text export lists

let snapshotDirectory: String? = argument("-snapshot")

func argument(_ name: String) -> String? {
    let all = CommandLine.arguments
    guard let i = all.firstIndex(of: name), i + 1 < all.count else { return nil }
    return all[i + 1]
}

@MainActor
var mainWindow: UIWindow? { UIApplication.shared.connectedScenes.compactMap { ($0 as? UIWindowScene)?.keyWindow }.first }

/// The app's own window as a PNG.
@MainActor
func snapshot(_ window: UIWindow, to path: String) {
    let picture = UIGraphicsImageRenderer(bounds: window.bounds).pngData { _ in window.drawHierarchy(in: window.bounds, afterScreenUpdates: false) }
    try? picture.write(to: URL(fileURLWithPath: path))
}

/// One line of the list: a test and how to run it.
struct Job: Identifiable {
    let id: String, title: String, group: String
    let run: @MainActor () async -> Measure
}

@MainActor
let jobs: [Job] =
    smoothTests.map { t in Job(id: t.id, title: t.title, group: "Fluidité") { await t.run() } }
    + gpuTests.map { t in Job(id: t.id, title: t.title, group: "Puce graphique") { await measure(t) } }
    + serverTests.map { t in Job(id: t.id, title: t.title, group: "Comme l'écran d'iOS") { await measure(t) } }
    + [1, 10, 100].map { n in Job(id: "envoi-\(n)", title: "Envoi de \(n) passe\(n > 1 ? "s" : "")", group: "Coût pour le processeur") { await measureSubmit(n) } }
    + gpuChecks.filter { $0.id != "gpu-charge" && $0.id != "gpu-calcul" }.map { c in
        Job(id: c.id, title: c.title, group: "Images justes") {
            let o = await c.run()
            return Measure(id: c.id, title: c.title, status: o.status, note: o.detail)
        }
    }

@MainActor
final class Bench: ObservableObject {
    static let shared = Bench()
    @Published private(set) var run: Run?
    @Published private(set) var current: String?
    private var left = false   // the app lost the screen during a test
    private let folder = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
    private var file: URL { folder.appendingPathComponent("mesures.json") }

    init() {
        let reader = JSONDecoder()
        reader.dateDecodingStrategy = .iso8601
        if let data = try? Data(contentsOf: file) { run = try? reader.decode(Run.self, from: data) }
        // written before the test and never replaced: the app died in it
        if let i = run?.tests.firstIndex(where: { $0.status == .running }) {
            (run!.tests[i].status, run!.tests[i].note) = (.fail, "l'app s'est arrêtée pendant ce test")
            save()
            sys_console(line(run!.tests[i]))
        }
        NotificationCenter.default.addObserver(forName: UIApplication.willResignActiveNotification, object: nil, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated { self?.left = true }
        }
    }

    func measure(of id: String) -> Measure? { run?.tests.first { $0.id == id } }

    func start(_ chosen: [Job]) async {
        guard current == nil else { return }
        current = ""
        UIApplication.shared.isIdleTimerDisabled = true
        let screen = mainWindow?.windowScene?.screen
        run = Run(workload: workload, date: Date(), ios: UIDevice.current.systemVersion, kernel: sys_text("kern.osrelease", nil) ?? "?",
                  driver: GPU.shared.device?.name ?? "aucun", scale: Double(screen?.scale ?? 0), width: Int(screen?.nativeBounds.width ?? 0), height: Int(screen?.nativeBounds.height ?? 0),
                  uptimeSeconds: Int(ProcessInfo.processInfo.systemUptime), tests: chosen.map { Measure(id: $0.id, title: $0.title, status: .waiting) })
        sys_console("\(consolePrefix) debut charge=\(workload) tests=\(chosen.count) ios=\(run!.ios) noyau=\(run!.kernel) pilote=\"\(run!.driver)\"")
        for (i, job) in chosen.enumerated() {
            current = job.id
            left = false
            run!.tests[i].status = .running
            save()
            sys_console("\(consolePrefix) lance \(job.id)")   // the kernel's own "fps:" lines between this one and the next are this test's
            var m = await job.run()
            if left { (m.status, m.note) = (.fail, "mesure perdue : l'app n'était plus au premier plan") }
            run!.tests[i] = m
            save()
            sys_console(line(m))
        }
        sys_console("\(consolePrefix) fin")
        save(copy: true)
        UIApplication.shared.isIdleTimerDisabled = false
        current = nil
    }

    func start(url: URL) {
        let wanted = url.host ?? ""
        let chosen = wanted == "all" ? jobs : jobs.filter { $0.id == wanted }
        guard !chosen.isEmpty else { sys_console("\(consolePrefix) test inconnu"); return }
        Task { await start(chosen) }
    }

    private func save(copy: Bool = false) {
        let writer = JSONEncoder()
        writer.outputFormatting = [.prettyPrinted, .sortedKeys]
        writer.dateEncodingStrategy = .iso8601
        guard let run, let data = try? writer.encode(run) else { return }
        try? data.write(to: file, options: .atomic)
        if copy { try? data.write(to: folder.appendingPathComponent("mesures-\(Int(run.date.timeIntervalSince1970)).json"), options: .atomic) }
    }

    /// key=value, in ms; "nd" where there is no figure.
    private func line(_ m: Measure) -> String {
        func n(_ v: Double?) -> String { v.map { String(format: "%.3f", $0) } ?? "nd" }
        func d(_ name: String, _ v: Durations?) -> String { v.map { "\(name)=\(n($0.mean))/\(n($0.median))/\(n($0.p95))/\(n($0.worst))" } ?? "\(name)=nd" }
        func p(_ name: String, _ v: Pace?) -> String {
            v.map { "\(name)=\(String(format: "%.1f", $0.perSecond))ips/\(n($0.meanMs))/\(n($0.worstMs)) \(name)_17_34_50=\($0.over17)/\($0.over34)/\($0.over50) \(name)_10_18_26_34_50_plus=\($0.spread.map(String.init).joined(separator: "/"))" } ?? "\(name)=nd"
        }
        let words: [Status: String] = [.pass: "ok", .fail: "echec", .unsupported: "impossible", .measured: "mesure", .waiting: "attente", .running: "encours"]
        var parts = ["\(consolePrefix) resultat \(m.id) \(words[m.status]!)"]
        if smoothTests.contains(where: { $0.id == m.id }) { parts += [p("ecran", m.screen), p("app", m.app)] }
        if m.frame != nil { parts += [d("gpu", m.gpu), d("image", m.frame), d("envoi", m.encode), "pipelines=\(n(m.pipelineMs))"] }
        if m.processorMs != nil { parts.append("processeur=\(n(m.processorMs))") }
        if let a = m.before, let b = m.after {
            func c(_ x: Condition) -> String { "\(x.batteryC.map { "\(Int($0))" } ?? "nd")C,\(x.coresMHz.map { $0.map(String.init).joined(separator: "/") } ?? "nd")" }
            parts.append("avant=\(c(a)) apres=\(c(b))")
        }
        if !m.note.isEmpty { parts.append("note=\"\(m.note.replacingOccurrences(of: "\n", with: " "))\"") }
        return parts.joined(separator: " ")
    }
}

// MARK: - The page

private func ms(_ v: Double) -> String { "\(v.formatted(.number.precision(.fractionLength(v < 10 ? 2 : 1)))) ms" }

extension Measure {
    /// The one figure of the list.
    var headline: String {
        switch status {
        case .waiting, .running, .unsupported: return status.word
        case .fail: return "échec"
        default: break
        }
        if let screen { return "\(Int(screen.perSecond.rounded())) images/s" }
        if app != nil { return "écran : non disponible" }
        if id.hasPrefix("envoi") { return encode.map { ms($0.median) } ?? "non disponible" }
        if let gpu { return ms(gpu.median) }
        if frame != nil { return "non disponible" }
        return status.word
    }

    var rows: [(String, String)] {
        let none = "non disponible"
        var r: [(String, String)] = [("Résultat", status.word)]
        if !note.isEmpty { r.append(("Détail", note)) }
        func pace(_ name: String, _ p: Pace?) {
            guard let p else { r.append((name, none)); return }
            r += [(name, "\(p.perSecond.formatted(.number.precision(.fractionLength(1)))) par seconde"), ("  moyenne, pire", "\(ms(p.meanMs)), \(ms(p.worstMs))"),
                  ("  plus de 17, 34, 50 ms", "\(p.over17), \(p.over34), \(p.over50)"),
                  ("  moins de 10, 18, 26, 34, 50 ms, puis plus", p.spread.map(String.init).joined(separator: ", "))]
        }
        if app != nil {
            pace("Images à l'écran", screen)
            pace("Rythme de l'app", app)
        }
        func times(_ name: String, _ d: Durations?) {
            r.append((name, d.map { "\(ms($0.median)), pire \(ms($0.worst))" } ?? none))
        }
        if frame != nil {
            if !id.hasPrefix("envoi") { times("Temps de la puce", gpu) }
            times(id.hasPrefix("envoi") ? "Envoi et attente" : "D'une image à la suivante", frame)
            times("Préparer et envoyer", encode)
        }
        if let processorMs { r.append(("Processeur, par image", ms(processorMs))) }
        if let pipelineMs { r.append(("Préparation du test", ms(pipelineMs))) }
        if let before { r.append(("Avant", before.text)) }
        if let after { r.append(("Après", after.text)) }
        return r
    }
}

struct Page: View {
    @ObservedObject var bench = Bench.shared
    private let groups = ["Fluidité", "Puce graphique", "Comme l'écran d'iOS", "Coût pour le processeur", "Images justes"]

    var body: some View {
        NavigationStack {
            List {
                Section {
                    LabeledContent("Puce", value: GPU.shared.device?.name ?? "aucune, vue de cette app")
                    LabeledContent("Dernier essai", value: bench.run.map { $0.date.formatted(date: .abbreviated, time: .shortened) } ?? "aucun")
                    Button { Task { await bench.start(jobs) } } label: {
                        Text(bench.current == nil ? "Tout lancer" : "En cours : \(jobs.first { $0.id == bench.current }?.title ?? "…")")
                            .frame(maxWidth: .infinity).padding(.vertical, 6).font(.headline)
                    }
                    .disabled(bench.current != nil)
                } footer: {
                    Text("Environ 2 minutes. Ne touchez pas l'écran. Les temps de la puce changent avec sa vitesse, que l'app ne peut pas lire.")
                }
                ForEach(groups, id: \.self) { group in
                    Section(group) {
                        ForEach(jobs.filter { $0.group == group }) { job in
                            NavigationLink(value: job.id) { row(job) }
                        }
                    }
                }
            }
            .navigationTitle("S10 Monitor")
            .navigationDestination(for: String.self) { id in Detail(id: id) }
        }
    }

    private func row(_ job: Job) -> some View {
        let m = bench.measure(of: job.id)
        return LabeledContent(job.title) {
            Text(m?.headline ?? "–").monospacedDigit()
                .foregroundStyle(m?.status == .fail ? .red : m?.status == .pass || m?.status == .measured ? .primary : .secondary)
        }
    }
}

struct Detail: View {
    let id: String
    @ObservedObject var bench = Bench.shared
    var body: some View {
        let job = jobs.first { $0.id == id }
        List {
            if let m = bench.measure(of: id) {
                ForEach(Array(m.rows.enumerated()), id: \.offset) { _, row in
                    VStack(alignment: .leading, spacing: 2) {
                        Text(row.0).font(.footnote).foregroundStyle(.secondary)
                        Text(row.1).monospacedDigit()
                    }
                }
            } else { Text("Jamais lancé") }
            Button("Lancer ce test") { if let job { Task { await bench.start([job]) } } }.disabled(bench.current != nil)
        }
        .navigationTitle(job?.title ?? id)
    }
}

@main
struct S10Monitor: App {
    @MainActor private static var began = false

    /// What the launch arguments ask, once: the page appears again after each full-screen test.
    private func launched() {
        guard !Self.began else { return }
        Self.began = true
        let arguments = CommandLine.arguments
        if arguments.contains("-selftest") { exit(selfTest() ? 0 : 1) }
        guard arguments.contains("-all") else { return }
        Task {
            try? await Task.sleep(for: .seconds(1))
            await Bench.shared.start(jobs)
            try? await Task.sleep(for: .seconds(1))
            if let folder = snapshotDirectory, let window = mainWindow { snapshot(window, to: "\(folder)/resultats.png") }
            if arguments.contains("-quit") { exit(0) }
        }
    }

    var body: some Scene {
        WindowGroup {
            Page()
                .onOpenURL { Bench.shared.start(url: $0) }
                .onAppear(perform: launched)
        }
    }
}
