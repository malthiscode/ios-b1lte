// The GPU's speed, away from the screen. Fixed work, so that two boot images compare: any change of a test's work, here or
// in its shaders, raises `workload`.
import Metal
import UIKit

let workload = 1

/// Durations in ms.
struct Durations: Codable {
    var count = 0, mean = 0.0, median = 0.0, p95 = 0.0, worst = 0.0
    init?(_ all: [Double]) {
        guard !all.isEmpty else { return nil }
        let s = all.sorted()
        (count, mean, worst) = (s.count, s.reduce(0, +) / Double(s.count), s.last!)
        (median, p95) = (s[(s.count - 1) / 2], s[Int((Double(s.count) * 0.95).rounded(.up)) - 1])
    }
}

/// Images on the screen, or an app's turn to draw them: how far apart they came.
struct Pace: Codable {
    var perSecond: Double, meanMs: Double, worstMs: Double
    var over17 = 0, over34 = 0, over50 = 0
    /// How many gaps are under 10, 18, 26, 34 and 50 ms (each counted once), then over 50.
    var spread = [Int](repeating: 0, count: 6)
    static let steps = [10.0, 18, 26, 34, 50]
    /// The display's own beat moves by that much, and a late image is late by 16.7 ms at least.
    static let margin = 1.5

    init?(_ times: [Double]) {   // seconds, in order
        guard times.count > 2, let first = times.first, let last = times.last, last > first else { return nil }
        let gaps = zip(times, times.dropFirst()).map { ($1 - $0) * 1000 }
        perSecond = Double(gaps.count) / (last - first)
        meanMs = gaps.reduce(0, +) / Double(gaps.count)
        worstMs = gaps.max()!
        for g in gaps { spread[Self.steps.firstIndex { g < $0 } ?? 5] += 1 }
        over17 = gaps.filter { $0 > 17 + Self.margin }.count
        over34 = gaps.filter { $0 > 34 + Self.margin }.count
        over50 = gaps.filter { $0 > 50 + Self.margin }.count
    }
}

/// How warm and fast the phone is; nil: the system does not say.
struct Condition: Codable {
    var batteryC: Double?
    var iosThermalState: Int
    var coresMHz: [Int]?
    static func now() -> Condition {
        let battery = sys_number("kern.hakios.battery_temperature_c")?.doubleValue
        let mhz = (0..<Int32(ProcessInfo.processInfo.activeProcessorCount)).map { Int(sys_measure_mhz($0).rounded()) }
        return Condition(batteryC: battery.flatMap { $0 > -100 && $0 != 0 ? $0 : nil }, iosThermalState: ProcessInfo.processInfo.thermalState.rawValue,
                         coresMHz: mhz.contains(0) ? nil : mhz)
    }
    var text: String {
        let states = ["normal", "tiède", "chaud", "trop chaud"]
        let cores = coresMHz.map { $0.map(String.init).joined(separator: " ") + " MHz" } ?? "vitesses non disponibles"
        return "\(states.indices.contains(iosThermalState) ? states[iosThermalState] : "?"), batterie \(batteryC.map { "\(Int($0)) °C" } ?? "non disponible"), \(cores)"
    }
}

struct Measure: Codable, Identifiable {
    var id: String
    var title: String
    var status: Status
    var note = ""                     // why it failed, or what was checked
    var pipelineMs: Double?           // making its pipelines (compiled, or found in a cache)
    var frame: Durations?             // from one finished frame to the next, two in flight
    var gpu: Durations?               // GPUEndTime - GPUStartTime; on our driver: from the first submit to the end of the wait
    var encode: Durations?            // the calling thread, encode and commit
    var processorMs: Double?          // the whole app's processor time a frame
    var screen: Pace?                 // from the kernel's count of images shown
    var app: Pace?                    // from the app's display link
    var before: Condition?
    var after: Condition?
}

struct Run: Codable {
    var app = 1, workload = 1
    var date: Date, ios: String, kernel: String, driver: String, scale: Double, width: Int, height: Int
    var uptimeSeconds: Int
    var tests: [Measure]
}

/// One GPU test: `prepare` makes what it needs and gives back the frame's encoder and the check of its picture.
struct GPUTest {
    typealias Frame = (MTLCommandBuffer) throws -> Void
    let id: String, title: String
    var seconds = 4.0
    let prepare: () throws -> (frame: Frame, check: () throws -> Outcome)
}

private let side = 1024

/// `draw` in one pass over `target`.
private func onePass(_ commands: MTLCommandBuffer, _ target: MTLTexture, _ pipeline: MTLRenderPipelineState, depth: MTLTexture? = nil,
                     clear: MTLClearColor = MTLClearColor(red: 0, green: 0, blue: 0, alpha: 1), _ draw: (MTLRenderCommandEncoder) throws -> Void) throws {
    let e = try GPU.shared.encoder(commands, GPU.shared.pass(target, depth: depth, clear: clear))
    e.setRenderPipelineState(pipeline)
    try draw(e)
    e.endEncoding()
}

private func triangle(_ e: MTLRenderCommandEncoder) { e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3) }

/// The pixels of `points` only: a color each.
private func judge(_ got: Picture, at points: [(x: Int, y: Int, color: SIMD3<Float>)], tolerance: Int) -> Outcome {
    let bad = points.filter { p in
        (0..<3).contains { abs(Float(got.bytes[(p.y * got.size + p.x) * 4 + $0]) - p.color[$0] * 255) > Float(tolerance) }
    }.count
    return Outcome(bad == 0 ? .pass : .fail, bad == 0 ? "\(points.count) points vérifiés" : "\(bad) points faux sur \(points.count)", got: got)
}

let gpuTests: [GPUTest] = [
    GPUTest(id: "remplissage", title: "Remplissage", prepare: {   // 8 passes of 2048 x 2048, one drawing each: 34 million pixels
        let gpu = GPU.shared, pipeline = try gpu.pipeline("plain_vertex", "color_fragment")
        let targets = try (0..<2).map { _ in try gpu.texture(2048, .rgba8Unorm) }
        let colors: [SIMD4<Float>] = (0..<8).map { [Float($0) / 8, 0.5, 1 - Float($0) / 8, 1] }
        let frame: GPUTest.Frame = { commands in
            for i in 0..<8 {
                try onePass(commands, targets[i % 2], pipeline) { e in
                    var c = colors[i]
                    e.setFragmentBytes(&c, length: 16, index: 0)
                    triangle(e)
                }
            }
        }
        return (frame, {
            judge(try gpu.picture(2048) { try frame($0); return targets[1] }, made(2048) { _, _ in SIMD3(colors[7].x, colors[7].y, colors[7].z) }, tolerance: 1)
        })
    }),
    GPUTest(id: "melange", title: "Transparence", prepare: {   // 32 see-through layers over 1024 x 1024
        let gpu = GPU.shared, target = try gpu.texture(side, .rgba8Unorm), pipeline = try gpu.pipeline("plain_vertex", "color_fragment", blend: true)
        let layer: (Int) -> SIMD4<Float> = { [$0 % 2 == 0 ? 0.8 : 0.2, Float($0) / 32, 0.6, 0.25] }
        let frame: GPUTest.Frame = { commands in
            try onePass(commands, target, pipeline) { e in
                for i in 0..<32 {
                    var c = layer(i)
                    e.setFragmentBytes(&c, length: 16, index: 0)
                    triangle(e)
                }
            }
        }
        var sum = SIMD3<Float>.zero
        for i in 0..<32 { let c = layer(i); sum = sum * 0.75 + SIMD3(c.x, c.y, c.z) * 0.25 }
        let expected = sum
        return (frame, { judge(try gpu.picture(side) { try frame($0); return target }, made(side) { _, _ in expected }, tolerance: 4) })
    }),
    GPUTest(id: "textures", title: "Lecture d'images", prepare: {   // 4 passes of 1024 x 1024, 16 filtered reads a pixel
        let gpu = GPU.shared, pipeline = try gpu.pipeline("full_vertex", "sample_fragment"), target = try gpu.texture(side, .rgba8Unorm)
        let source = try gpu.texture(side, .rgba8Unorm, usage: .shaderRead)
        let picture = made(side) { SIMD3(Float($0) / 1023, Float($1) / 1023, 0.5) }
        source.replace(region: MTLRegionMake2D(0, 0, side, side), mipmapLevel: 0, withBytes: picture.bytes, bytesPerRow: side * 4)
        let frame: GPUTest.Frame = { commands in
            for _ in 0..<4 {
                try onePass(commands, target, pipeline) { e in
                    e.setFragmentTexture(source, index: 0)
                    triangle(e)
                }
            }
        }
        return (frame, { judge(try gpu.picture(side) { try frame($0); return target }, picture, tolerance: 2) })
    }),
    GPUTest(id: "dessins", title: "Beaucoup de petits dessins", prepare: {   // 4096 drawings of 16 x 16 in one pass
        let gpu = GPU.shared, target = try gpu.texture(side, .rgba8Unorm), pipeline = try gpu.pipeline("tile_vertex", "tile_fragment")
        let color: (Int) -> SIMD4<Float> = { [Float($0 % 64) / 63, Float($0 / 64) / 63, Float($0 % 3) / 2, 1] }
        let frame: GPUTest.Frame = { commands in
            try onePass(commands, target, pipeline) { e in
                for i in 0..<4096 {
                    var data: [SIMD4<Float>] = [[Float(i % 64) / 64, Float(i / 64) / 64, 1.0 / 64, 1.0 / 64], color(i)]
                    e.setVertexBytes(&data, length: 32, index: 0)
                    e.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
                }
            }
        }
        return (frame, { judge(try gpu.picture(side) { try frame($0); return target }, made(side) { x, y in
            let c = color(y / 16 * 64 + x / 16)
            return SIMD3(c.x, c.y, c.z)
        }, tolerance: 1) })
    }),
    GPUTest(id: "passes", title: "Beaucoup de petites passes", prepare: {   // 128 passes of 64 x 64
        let gpu = GPU.shared, pipeline = try gpu.pipeline("tile_vertex", "tile_fragment"), targets = try (0..<128).map { _ in try gpu.texture(64, .rgba8Unorm) }
        return ({ try smallPasses($0, targets, pipeline) }, {
            var wrong = 0
            for i in [0, 1, 63, 64, 127] {
                let one = judge(try gpu.picture(64) { try smallPasses($0, targets, pipeline); return targets[i] }, smallPicture(i), tolerance: 1)
                if one.status != .pass { wrong += 1 }
            }
            return Outcome(wrong == 0 ? .pass : .fail, wrong == 0 ? "5 passes sur 128 vérifiées" : "\(wrong) passes fausses sur 5 regardées")
        })
    }),
    GPUTest(id: "calcul", title: "Calcul", prepare: {   // 2 million numbers mixed 16 times
        let gpu = GPU.shared, (device, _, library) = try gpu.ready(), n = 1 << 21
        guard let function = library.makeFunction(name: "hash_kernel") else { throw GPUProblem(text: "fonction de calcul refusée") }
        let pipeline = try device.makeComputePipelineState(function: function), a = try gpu.buffer(n * 4), b = try gpu.buffer(n * 4)
        let input = a.contents().bindMemory(to: UInt32.self, capacity: n), output = b.contents().bindMemory(to: UInt32.self, capacity: n)
        for i in 0..<n { input[i] = UInt32(truncatingIfNeeded: i &* 2654435761) }
        guard pipeline.maxTotalThreadsPerThreadgroup >= 64 else { throw GPUProblem(text: "groupes de moins de 64 calculs") }
        let frame: GPUTest.Frame = { commands in
            guard let e = commands.makeComputeCommandEncoder() else { throw GPUProblem(text: "passe de calcul refusée") }
            e.setComputePipelineState(pipeline)
            e.setBuffer(a, offset: 0, index: 0)
            e.setBuffer(b, offset: 0, index: 1)
            e.dispatchThreadgroups(MTLSize(width: n / 64, height: 1, depth: 1), threadsPerThreadgroup: MTLSize(width: 64, height: 1, depth: 1))
            e.endEncoding()
        }
        return (frame, {
            memset(output, 0, n * 4)
            guard let commands = try gpu.ready().1.makeCommandBuffer() else { throw GPUProblem(text: "commandes refusées") }
            try frame(commands)
            try gpu.finish(commands)
            let looked = stride(from: 0, to: n, by: 7), bad = looked.filter { hashed(input[$0], $0) != output[$0] }.count
            return Outcome(bad == 0 ? .pass : .fail, bad == 0 ? "\(n / 7 + 1) résultats vérifiés" : "\(bad) résultats faux sur \(n / 7 + 1)")
        })
    }),
    GPUTest(id: "geometrie", title: "Géométrie", prepare: {   // the sphere of patches, 64 times over itself
        let gpu = GPU.shared, pipeline = try gpu.pipeline("sphere_vertex", "normal_fragment", depth: true), nearest = try gpu.nearest()
        let points = spherePatches(12, 24), buffer = try gpu.buffer(points.count * 4)
        buffer.contents().copyMemory(from: points, byteCount: points.count * 4)
        let target = try gpu.texture(GPU.size, .rgba8Unorm), depth = try gpu.texture(GPU.size, .depth32Float, usage: .renderTarget)
        let frame: GPUTest.Frame = { commands in
            try onePass(commands, target, pipeline, depth: depth, clear: MTLClearColor(red: 0.1, green: 0.1, blue: 0.1, alpha: 1)) { e in
                e.setDepthStencilState(nearest)
                e.setVertexBuffer(buffer, offset: 0, index: 0)
                e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: points.count / 3, instanceCount: 64)
            }
        }
        return (frame, { judge(try gpu.picture { try frame($0); return target }, expectedSphere(), tolerance: 6) })
    }),
    GPUTest(id: "flou", title: "Flou", prepare: {   // 4 blurs of 9 x 9 one after the other, 8 passes of 1024 x 1024
        let gpu = GPU.shared, pipeline = try gpu.pipeline("full_vertex", "blur_fragment"), targets = try (0..<2).map { _ in try gpu.texture(side, .rgba8Unorm) }
        let source = try gpu.texture(side, .rgba8Unorm, usage: .shaderRead)
        let block: (Int, Int) -> SIMD3<Float> = { x, y in (x / 256 + y / 256) % 2 == 0 ? [0.8, 0.2, 0.4] : [0.2, 0.6, 1] }
        source.replace(region: MTLRegionMake2D(0, 0, side, side), mipmapLevel: 0, withBytes: made(side) { block($0, $1) }.bytes, bytesPerRow: side * 4)
        let frame: GPUTest.Frame = { commands in
            for i in 0..<8 {
                try onePass(commands, targets[i % 2], pipeline) { e in
                    var step: SIMD2<Int32> = i % 2 == 0 ? [1, 0] : [0, 1]
                    e.setFragmentTexture(i == 0 ? source : targets[1 - i % 2], index: 0)
                    e.setFragmentBytes(&step, length: 8, index: 0)
                    triangle(e)
                }
            }
        }
        // the middle of a block keeps its colour; two pixels on each side of an edge add up to both colours
        return (frame, {
            let got = try gpu.picture(side) { try frame($0); return targets[1] }
            var outcome = judge(got, at: (0..<16).map { i in
                let x = i % 4 * 256 + 128, y = i / 4 * 256 + 128
                return (x, y, block(x, y))
            }, tolerance: 6)
            let l = Int(got.bytes[(128 * side + 255) * 4]), r = Int(got.bytes[(128 * side + 256) * 4])
            if abs(l + r - 255) > 12 || !(100...155).contains(l) { (outcome.status, outcome.detail) = (.fail, "bord mal flouté (\(l) et \(r))") }
            return outcome
        })
    }),
]

private func hashed(_ v: UInt32, _ i: Int) -> UInt32 {
    var x = v ^ UInt32(i)
    for _ in 0..<16 { x ^= x << 13; x ^= x >> 17; x ^= x << 5 }
    return x
}

/// Pass i clears its target to grey and draws a square in the middle.
private func smallPasses(_ commands: MTLCommandBuffer, _ targets: [MTLTexture], _ pipeline: MTLRenderPipelineState) throws {
    for (i, target) in targets.enumerated() {
        try onePass(commands, target, pipeline, clear: MTLClearColor(red: 0.5, green: 0.5, blue: 0.5, alpha: 1)) { e in
            var data: [SIMD4<Float>] = [[0.25, 0.25, 0.5, 0.5], [Float(i) / 127, 1, 0, 1]]
            e.setVertexBytes(&data, length: 32, index: 0)
            e.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
        }
    }
}

private func smallPicture(_ i: Int) -> Picture {
    made(64) { x, y in (16..<48).contains(x) && (16..<48).contains(y) ? [Float(i) / 127, 1, 0] : [0.5, 0.5, 0.5] }
}

private func now() -> Double { CACurrentMediaTime() }
func processorSeconds() -> Double { sys_own_cost()["cpu"]?.doubleValue ?? 0 }

/// Runs a test for its seconds, two frames in flight, after half a second that does not count.
func measure(_ test: GPUTest) async -> Measure {
    await inBackground {
        var m = Measure(id: test.id, title: test.title, status: .measured)
        m.before = Condition.now()
        do {
            var began = now()
            let (frame, check) = try test.prepare(), queue = try GPU.shared.ready().1
            m.pipelineMs = (now() - began) * 1000

            let lock = NSLock(), room = DispatchSemaphore(value: 2)
            var ends: [Double] = [], gpu: [Double] = [], problem: String?, counts = false
            var encodes: [Double] = [], cpu = 0.0
            began = now()
            while now() - began < test.seconds + 0.5 {
                guard room.wait(timeout: .now() + 10) == .success else { throw GPUProblem(text: "le GPU n'a pas fini en 10 s") }
                if !counts, now() - began > 0.5 {
                    lock.withLock { counts = true; ends = []; gpu = [] }
                    (encodes, cpu) = ([], processorSeconds())
                }
                if let problem = lock.withLock({ problem }) { room.signal(); throw GPUProblem(text: problem) }
                let t = now()
                guard let commands = queue.makeCommandBuffer() else { room.signal(); throw GPUProblem(text: "commandes refusées") }
                do { try frame(commands) } catch { room.signal(); throw error }
                commands.addCompletedHandler { done in
                    let at = now(), took = (done.gpuEndTime - done.gpuStartTime) * 1000
                    lock.withLock {
                        ends.append(at)
                        if done.gpuStartTime > 0, took > 0 { gpu.append(took) }
                        if done.status != .completed { problem = "travail raté : \(done.error?.localizedDescription ?? "sans raison")" }
                    }
                    room.signal()
                }
                commands.commit()
                encodes.append((now() - t) * 1000)
            }
            for _ in 0..<2 { guard room.wait(timeout: .now() + 10) == .success else { throw GPUProblem(text: "le GPU n'a pas fini en 10 s") } }
            for _ in 0..<2 { room.signal() }
            if let problem { throw GPUProblem(text: problem) }
            guard ends.count >= 10 else { throw GPUProblem(text: "\(ends.count) image\(ends.count > 1 ? "s" : "") seulement en \(Int(test.seconds)) s : pas de mesure") }
            m.processorMs = encodes.isEmpty ? nil : (processorSeconds() - cpu) * 1000 / Double(encodes.count)
            m.frame = Durations(zip(ends, ends.dropFirst()).map { max(0, $1 - $0) * 1000 })
            m.gpu = Durations(gpu)
            m.encode = Durations(encodes)
            let verdict = try check()   // the same commands once more, read back
            (m.status, m.note) = (verdict.status, verdict.detail)
        } catch let p as GPUProblem { (m.status, m.note) = (p.unsupported ? .unsupported : .fail, p.text) } catch {
            (m.status, m.note) = (.fail, error.localizedDescription)
        }
        m.after = Condition.now()
        return m
    }
}

/// The processor's side of a command buffer of `count` passes: 60 times, each waited for.
func measureSubmit(_ count: Int) async -> Measure {
    await inBackground {
        var m = Measure(id: "envoi-\(count)", title: "Envoi de \(count) passe\(count > 1 ? "s" : "")", status: .measured)
        m.before = Condition.now()
        do {
            let gpu = GPU.shared, pipeline = try gpu.pipeline("tile_vertex", "tile_fragment"), targets = try (0..<count).map { _ in try gpu.texture(64, .rgba8Unorm) }
            var encodes: [Double] = [], whole: [Double] = [], cpu = 0.0
            for i in 0..<65 {
                if i == 5 { (encodes, whole, cpu) = ([], [], processorSeconds()) }
                guard let commands = try gpu.ready().1.makeCommandBuffer() else { throw GPUProblem(text: "commandes refusées") }
                let done = DispatchSemaphore(value: 0)
                commands.addCompletedHandler { _ in done.signal() }
                let t = now()
                try smallPasses(commands, targets, pipeline)
                commands.commit()
                encodes.append((now() - t) * 1000)
                guard done.wait(timeout: .now() + 10) == .success else { throw GPUProblem(text: "le GPU n'a pas fini en 10 s") }
                whole.append((now() - t) * 1000)
                guard commands.status == .completed else { throw GPUProblem(text: "travail raté") }
            }
            m.processorMs = (processorSeconds() - cpu) * 1000 / 60
            (m.encode, m.frame) = (Durations(encodes), Durations(whole))
            m.note = "60 envois, image non vérifiée"
        } catch let p as GPUProblem { (m.status, m.note) = (p.unsupported ? .unsupported : .fail, p.text) } catch {
            (m.status, m.note) = (.fail, error.localizedDescription)
        }
        m.after = Condition.now()
        return m
    }
}
