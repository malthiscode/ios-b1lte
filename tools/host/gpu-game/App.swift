// S10 Arcade: a small 3D game that is also a sight test of the GPU, and a load that grows.
import ImageIO
import MetalKit
import SwiftUI
import UniformTypeIdentifiers

enum Mode: Equatable { case menu, play, load, look }

/// One line for the computer (/dev/console goes over USB), and the system log.
func tell(_ line: String) {
    NSLog("S10Arcade: %@", line)
    if let f = fopen("/dev/console", "w") { fputs("S10Arcade: \(line)\n", f); fclose(f) }
}

func batteryDegrees() -> Double? {
    var v = [UInt8](repeating: 0, count: 8), size = 8
    guard sysctlbyname("kern.hakios.battery_temperature_c", &v, &size, nil, 0) == 0, size == 4 || size == 8 else { return nil }
    let n = v.withUnsafeBytes { size == 8 ? Int($0.load(as: Int64.self)) : Int($0.load(as: Int32.self)) }
    return n > -100 && n != 0 ? Double(n) : nil     // (0 and -273: not known)
}

@MainActor
final class Stage: NSObject, ObservableObject, MTKViewDelegate {
    @Published private(set) var mode = Mode.menu
    @Published private(set) var run = Run(auto: true)
    @Published private(set) var pace = ""
    @Published private(set) var results: [String] = []
    @Published private(set) var trouble: String?
    @Published private(set) var index = 0
    @Published private(set) var verdicts: [String: Bool] = [:]
    let view = MTKView()
    private var renderer: Renderer?, meter = Meter(), before = CACurrentMediaTime(), began = CACurrentMediaTime(), second = CACurrentMediaTime()
    private var levelRates: [Double] = [], levelGPU: [Double] = [], levelWorst = 0.0, measured = 0, failed = 0

    override init() {
        super.init()
        do { renderer = try Renderer() } catch { trouble = (error as? Trouble)?.text ?? error.localizedDescription }
        tell(trouble ?? "ready on \(renderer!.device.name)")
        view.device = renderer?.device
        view.colorPixelFormat = .bgra8Unorm
        view.preferredFramesPerSecond = 60
        view.delegate = self
    }

    func go(_ to: Mode) {
        mode = to
        run = Run(auto: to != .play)
        (meter, began, before, second) = (Meter(), CACurrentMediaTime(), CACurrentMediaTime(), CACurrentMediaTime())
        (levelRates, levelGPU, levelWorst, measured, failed, pace) = ([], [], 0, 0, 0, "")
        if to == .load { results = [] }
        if to == .look { index = 0; verdicts = [:]; tell("look: \(tests[0].id)") }
        UIApplication.shared.isIdleTimerDisabled = to != .menu
    }

    func steer(_ by: CGSize, from: SIMD2<Float>) { run.aim = from + SIMD2(Float(by.width), -Float(by.height)) / 90 }

    func verdict(_ good: Bool) {
        verdicts[tests[index].id] = good
        tell("look: \(tests[index].id): \(good ? "good" : "WRONG") (\(pace))")
        if index + 1 < tests.count { index += 1; began = CACurrentMediaTime(); meter = Meter(); tell("look: \(tests[index].id)") }
        else { go(.menu); tell("look: \(wrong.isEmpty ? "all good" : "wrong: " + wrong.joined(separator: ", "))") }
    }
    var wrong: [String] { tests.filter { verdicts[$0.id] == false }.map(\.title) }

    func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {}

    func draw(in view: MTKView) {
        let now = CACurrentMediaTime(), dt = Float(min(now - before, 0.1))
        before = now
        if mode != .look { run.step(dt) }
        if mode == .menu, run.time > 25 { run = Run(auto: true) }      // the menu's background stays light
        let picture = mode == .look ? tests[index].make(Float(now - began)) : run.picture
        guard let renderer, let drawable = view.currentDrawable, let commands = renderer.draw(picture, into: drawable.texture) else { return }
        let samples = renderer.samples
        commands.present(drawable)
        commands.addCompletedHandler { [weak self] done in
            let at = CACurrentMediaTime(), ms = (done.gpuEndTime - done.gpuStartTime) * 1000, ok = done.status == .completed
            Task { @MainActor in self?.finished(at, ms, ok, samples: samples) }
        }
        commands.commit()
        if now - second >= 1 { second = now; everySecond() }
    }

    private func finished(_ at: Double, _ ms: Double, _ ok: Bool, samples: Int) {
        meter.finished(at: at, gpu: ms)
        guard let renderer, samples == renderer.samples, !ok || renderer.refused else { return }
        failed += 1
        if failed < 4 || failed % 100 == 0 { tell("a picture failed on the GPU (\(failed))") }
        // the driver of boot-hw48 cannot smooth edges in rgba16Float: without that, so that the rest can be seen
        if samples > 1, let plain = try? Renderer(samples: 1) {
            self.renderer = plain
            failed = 0
            trouble = "Le pilote refuse le lissage des bords (MSAA 4x) : images dessinées sans."
            tell("MSAA 4x refused: without it from here on")
        } else { trouble = "Le GPU a raté \(failed) images." }
    }

    private func everySecond() {
        guard let m = meter.take() else { return }
        pace = String(format: "%.0f images/s, pire %.0f ms", m.rate, m.worst) + (m.gpu.map { String(format: ", GPU %.1f ms", $0) } ?? "")
        guard mode == .load else { return }
        let last = run.time > Run.levelSeconds * Float(Run.rocks.count) - 1.5
        if run.level == measured {
            levelRates.append(m.rate); levelWorst = max(levelWorst, m.worst)
            if let g = m.gpu { levelGPU.append(g) }
            if !last && (levelRates.count < 4 || levelRates.suffix(3).max()! >= 30) { return }
        }
        // a level is over, or three seconds in a row were under 30 a second
        let settled = levelRates.dropFirst(levelRates.count > 3 ? 1 : 0), rate = settled.reduce(0, +) / Double(max(settled.count, 1))
        var line = String(format: "%d rochers : %.0f images/s, pire %.0f ms", Run.rocks[measured], rate, levelWorst)
        if !levelGPU.isEmpty { line += String(format: ", GPU %.1f ms", levelGPU.reduce(0, +) / Double(levelGPU.count)) }
        if let c = batteryDegrees() { line += String(format: ", batterie %.0f °C", c) }
        if failed > 0 { line += ", \(failed) images ratées" }
        results.append(line)
        tell("load: \(line)")
        let slow = !last && run.level == measured
        (measured, levelRates, levelGPU, levelWorst) = (run.level, [], [], 0)
        if slow { results.append("Arrêt : moins de 30 images/s"); go(.menu) }
        else if last { go(.menu) }
    }
}

struct Screen: UIViewRepresentable {
    let view: UIView
    func makeUIView(context: Context) -> UIView { view }
    func updateUIView(_ view: UIView, context: Context) {}
}

struct Page: View {
    @StateObject private var stage = Stage()
    @State private var from: SIMD2<Float>?
    var body: some View {
        ZStack {
            Screen(view: stage.view).ignoresSafeArea()
                .gesture(DragGesture(minimumDistance: 0).onChanged { g in
                    guard stage.mode == .play else { return }
                    if from == nil { from = stage.run.aim }
                    stage.steer(g.translation, from: from!)
                }.onEnded { _ in from = nil })
            VStack {
                if let trouble = stage.trouble { Text(trouble).font(.footnote).foregroundStyle(.orange) }
                if stage.mode != .menu {
                    HStack(alignment: .top) {
                        VStack(alignment: .leading) {
                            Text(stage.pace)
                            if stage.mode != .look { Text("Niveau \(stage.run.level + 1), \(Run.rocks[stage.run.level]) rochers") }
                        }
                        Spacer()
                        if stage.mode == .play { Text("\(stage.run.score) points\n\(String(repeating: "♥", count: max(stage.run.lives, 0)))").multilineTextAlignment(.trailing) }
                        Button("Fermer") { stage.go(.menu) }.buttonStyle(.bordered)
                    }
                    .font(.footnote.monospacedDigit()).padding(.horizontal)
                }
                Spacer()
                if stage.mode == .menu { menu }
                if stage.mode == .play, stage.run.over {
                    VStack(spacing: 12) {
                        Text("Perdu ! \(stage.run.score) points").font(.title2.bold())
                        Button("Rejouer") { stage.go(.play) }.buttonStyle(.borderedProminent)
                    }.padding(24).background(.black.opacity(0.7), in: .rect(cornerRadius: 20))
                    Spacer()
                }
                if stage.mode == .look { question }
            }
            .foregroundStyle(.white)
        }
        .background(.black).preferredColorScheme(.dark).statusBarHidden()
    }

    private var menu: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("S10 Arcade").font(.largeTitle.bold())
            Button { stage.go(.play) } label: { Text("Jouer").frame(maxWidth: .infinity) }.buttonStyle(.borderedProminent)
            Button { stage.go(.look) } label: { Text("Test visuel du GPU").frame(maxWidth: .infinity) }.buttonStyle(.bordered)
            Button { stage.go(.load) } label: { Text("Charge automatique (90 s)").frame(maxWidth: .infinity) }.buttonStyle(.bordered)
            if stage.verdicts.count == tests.count {
                Text(stage.wrong.isEmpty ? "Test visuel : tout est correct." : "Test visuel, défauts : \(stage.wrong.joined(separator: ", ")).").font(.footnote)
            }
            ForEach(stage.results, id: \.self) { Text($0).font(.footnote.monospacedDigit()) }
        }
        .controlSize(.large).padding(20).background(.black.opacity(0.7), in: .rect(cornerRadius: 24)).padding()
    }

    private var question: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("\(stage.index + 1) sur \(tests.count) : \(tests[stage.index].title)").font(.headline)
            Text(tests[stage.index].expected).font(.footnote)
            HStack {
                Button { stage.verdict(false) } label: { Text("Défaut").frame(maxWidth: .infinity) }.buttonStyle(.bordered).tint(.red)
                Button { stage.verdict(true) } label: { Text("Correct").frame(maxWidth: .infinity) }.buttonStyle(.borderedProminent).tint(.green)
            }.controlSize(.large)
        }
        .padding(16).background(.black.opacity(0.7), in: .rect(cornerRadius: 20)).padding()
    }
}

/// `-shot DIR`: every test and three moments of the game, each at a fixed time, as PNG files.
func shots(_ directory: String) throws {
    let renderer = try Renderer(samples: CommandLine.arguments.contains("-plain") ? 1 : 4), w = 621, h = 1344
    var all = tests.map { ($0.id, $0.make(2)) }
    for seconds in [5, 45, 85] {
        var run = Run(auto: true)
        for _ in 0..<(seconds * 60) { run.step(1 / 60) }
        all.append(("jeu-\(seconds)", run.picture))
    }
    let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm, width: w, height: h, mipmapped: false)
    (d.usage, d.storageMode) = (.renderTarget, .private)
    guard let target = renderer.device.makeTexture(descriptor: d), let out = renderer.device.makeBuffer(length: w * h * 4) else { throw Trouble(text: "mémoire refusée") }
    for (name, picture) in all {
        guard let c = renderer.draw(picture, into: target), let e = c.makeBlitCommandEncoder() else { throw Trouble(text: "\(name) refusé") }
        e.copy(from: target, sourceSlice: 0, sourceLevel: 0, sourceOrigin: MTLOrigin(), sourceSize: MTLSize(width: w, height: h, depth: 1),
               to: out, destinationOffset: 0, destinationBytesPerRow: w * 4, destinationBytesPerImage: w * h * 4)
        e.endEncoding(); c.commit(); c.waitUntilCompleted()
        if renderer.refused { throw Trouble(text: "\(name) : passe refusée") }
        if let error = c.error { throw Trouble(text: "\(name) : \(error.localizedDescription)") }
        let info = CGImageAlphaInfo.noneSkipFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue
        guard let image = CGContext(data: out.contents(), width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4, space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: info)?.makeImage(),
              let file = CGImageDestinationCreateWithURL(URL(fileURLWithPath: directory).appendingPathComponent(name + ".png") as CFURL, UTType.png.identifier as CFString, 1, nil)
        else { throw Trouble(text: "\(name) : pas d'image") }
        CGImageDestinationAddImage(file, image, nil)
        guard CGImageDestinationFinalize(file) else { throw Trouble(text: "\(name) : fichier refusé") }
    }
    print("\(all.count) pictures in \(directory)")
}

@main
struct S10Arcade: App {
    init() {
        let a = CommandLine.arguments
        if a.contains("-selftest") { exit(selfTest() ? 0 : 1) }
        if let i = a.firstIndex(of: "-shot"), i + 1 < a.count {
            do { try shots(a[i + 1]); exit(0) } catch { print((error as? Trouble)?.text ?? "\(error)"); exit(1) }
        }
    }
    var body: some Scene { WindowGroup { Page() } }
}
