// The GPU's tests: each draws away from the screen, reads the picture back and compares it with one the processor made.
import Metal
import MetalKit
import SwiftUI

struct GPUProblem: Error { let text: String; var unsupported = false }

final class GPU {
    static let shared = GPU()
    let device: MTLDevice?
    let queue: MTLCommandQueue?
    let library: MTLLibrary?
    init() {
        device = CommandLine.arguments.contains("-nogpu") ? nil : MTLCreateSystemDefaultDevice()
        queue = device?.makeCommandQueue()
        library = device?.makeDefaultLibrary()
    }
    static let size = 256

    func ready() throws -> (MTLDevice, MTLCommandQueue, MTLLibrary) {
        guard let device else { throw GPUProblem(text: "Metal ne donne pas de GPU à cette app", unsupported: true) }
        guard let queue else { throw GPUProblem(text: "file de commandes refusée") }
        guard let library else { throw GPUProblem(text: "bibliothèque de shaders refusée") }
        return (device, queue, library)
    }

    func pipeline(_ v: String, _ f: String, samples: Int = 1, depth: Bool = false,
                  format: MTLPixelFormat = .rgba8Unorm, blend: Bool = false, premultiplied: Bool = false) throws -> MTLRenderPipelineState {
        let (device, _, library) = try ready()
        let d = MTLRenderPipelineDescriptor()
        d.vertexFunction = library.makeFunction(name: v)
        d.fragmentFunction = library.makeFunction(name: f)
        d.colorAttachments[0].pixelFormat = format
        d.rasterSampleCount = samples
        if blend, let c = d.colorAttachments[0] {
            c.isBlendingEnabled = true
            (c.sourceRGBBlendFactor, c.destinationRGBBlendFactor) = (premultiplied ? .one : .sourceAlpha, .oneMinusSourceAlpha)
            (c.sourceAlphaBlendFactor, c.destinationAlphaBlendFactor) = (.one, .oneMinusSourceAlpha)
        }
        if depth { d.depthAttachmentPixelFormat = .depth32Float }
        guard d.vertexFunction != nil, d.fragmentFunction != nil else { throw GPUProblem(text: "fonction \(v) ou \(f) refusée") }
        do { return try device.makeRenderPipelineState(descriptor: d) } catch {
            throw GPUProblem(text: "pipeline refusé : \(error.localizedDescription)")
        }
    }

    /// The state that keeps the nearest point.
    func nearest() throws -> MTLDepthStencilState {
        let d = MTLDepthStencilDescriptor()
        d.depthCompareFunction = .less
        d.isDepthWriteEnabled = true
        guard let state = try ready().0.makeDepthStencilState(descriptor: d) else { throw GPUProblem(text: "état de profondeur refusé") }
        return state
    }

    func texture(_ size: Int, _ format: MTLPixelFormat, samples: Int = 1, usage: MTLTextureUsage = [.renderTarget, .shaderRead]) throws -> MTLTexture {
        let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: format, width: size, height: size, mipmapped: false)
        d.usage = usage
        d.storageMode = usage.contains(.renderTarget) ? .private : .shared
        if samples > 1 { (d.textureType, d.sampleCount) = (.type2DMultisample, samples) }
        guard let t = try ready().0.makeTexture(descriptor: d) else { throw GPUProblem(text: "texture refusée") }
        return t
    }

    func pass(_ target: MTLTexture, resolve: MTLTexture? = nil, depth: MTLTexture? = nil,
              clear: MTLClearColor = MTLClearColor(red: 1, green: 0, blue: 1, alpha: 1)) -> MTLRenderPassDescriptor {
        let p = MTLRenderPassDescriptor()
        p.colorAttachments[0].texture = target
        p.colorAttachments[0].loadAction = .clear
        p.colorAttachments[0].clearColor = clear
        p.colorAttachments[0].storeAction = resolve == nil ? .store : .multisampleResolve
        p.colorAttachments[0].resolveTexture = resolve
        if let depth {
            p.depthAttachment.texture = depth
            p.depthAttachment.loadAction = .clear
            p.depthAttachment.clearDepth = 1
            p.depthAttachment.storeAction = .dontCare
        }
        return p
    }

    func encoder(_ commands: MTLCommandBuffer, _ pass: MTLRenderPassDescriptor) throws -> MTLRenderCommandEncoder {
        guard let e = commands.makeRenderCommandEncoder(descriptor: pass) else { throw GPUProblem(text: "passe de dessin refusée") }
        return e
    }

    /// Runs the commands; waits 10 s at most, so that a stuck GPU is a failure and not a frozen app.
    func finish(_ commands: MTLCommandBuffer) throws {
        let done = DispatchSemaphore(value: 0)
        commands.addCompletedHandler { _ in done.signal() }
        commands.commit()
        guard done.wait(timeout: .now() + 10) == .success else { throw GPUProblem(text: "le GPU n'a pas fini en 10 s") }
        if commands.status != .completed {
            throw GPUProblem(text: "travail raté : \(commands.error?.localizedDescription ?? "sans raison")")
        }
    }

    func buffer(_ length: Int) throws -> MTLBuffer {
        guard let b = try ready().0.makeBuffer(length: length, options: .storageModeShared) else { throw GPUProblem(text: "tampon refusé") }
        return b
    }

    /// `draw` fills the command buffer and says which texture (rgba8, size x size) holds the picture.
    func picture(_ size: Int = GPU.size, _ draw: (MTLCommandBuffer) throws -> MTLTexture) throws -> Picture {
        let out = try buffer(size * size * 4)
        memset(out.contents(), 0xAA, out.length)   // what nothing wrote does not look like a picture
        guard let commands = try ready().1.makeCommandBuffer() else { throw GPUProblem(text: "commandes refusées") }
        let target = try draw(commands)
        guard let blit = commands.makeBlitCommandEncoder() else { throw GPUProblem(text: "passe de copie refusée") }
        blit.copy(from: target, sourceSlice: 0, sourceLevel: 0, sourceOrigin: MTLOrigin(), sourceSize: MTLSize(width: size, height: size, depth: 1),
                  to: out, destinationOffset: 0, destinationBytesPerRow: size * 4, destinationBytesPerImage: size * size * 4)
        blit.endEncoding()
        try finish(commands)
        return Picture(size: size, bytes: Array(UnsafeRawBufferPointer(start: out.contents(), count: out.length)))
    }
}

/// The picture whose pixel (x, y) is `color`, each channel from 0 to 1; nil: not checked.
func made(_ size: Int = GPU.size, _ color: (Int, Int) -> SIMD3<Float>?) -> Picture {
    var bytes = [UInt8](repeating: 0, count: size * size * 4)
    for y in 0..<size {
        for x in 0..<size {
            guard let c = color(x, y) else { continue }
            let p = (y * size + x) * 4
            for k in 0..<3 { bytes[p + k] = UInt8((min(max(c[k], 0), 1) * 255).rounded()) }
            bytes[p + 3] = 255
        }
    }
    return Picture(size: size, bytes: bytes)
}

/// The verdict on a picture: every checked pixel within `tolerance`.
func judge(_ got: Picture, _ expected: Picture, tolerance: Int) -> Outcome {
    let d = got.differences(from: expected, tolerance: tolerance)
    let text = d.bad == 0 ? "\(d.checked) pixels vérifiés" : "\(d.bad) pixels faux sur \(d.checked) (écart de plus de \(tolerance) sur 255)"
    return Outcome(d.bad == 0 && d.checked > 0 ? .pass : .fail, text, expected: expected, got: got)
}

func attempt(_ expected: Picture? = nil, _ work: @escaping () throws -> Outcome) async -> Outcome {
    await inBackground {
        do { return try work() } catch let p as GPUProblem {
            return Outcome(p.unsupported ? .unsupported : .fail, p.text, expected: expected)
        } catch { return Outcome(.fail, error.localizedDescription, expected: expected) }
    }
}

// MARK: - The expected pictures, by the processor

func expectedGradient() -> Picture {
    made { x, y in SIMD3((Float(x) + 0.5) / Float(GPU.size), (Float(y) + 0.5) / Float(GPU.size), 0.5) }
}

func expectedSphere() -> Picture {
    made { px, py in
        let half = Float(GPU.size) / 2
        let x = ((Float(px) + 0.5) / half - 1) / 0.9, y = (1 - (Float(py) + 0.5) / half) / 0.9, r = x * x + y * y
        if r > 1.03 { return SIMD3(repeating: 0.1) }
        return r > 0.97 ? nil : SIMD3(x, y, (1 - r).squareRoot()) * 0.5 + 0.5   // the very edge depends on the triangles
    }
}

func expectedEdges() -> Picture {
    let p: [SIMD2<Float>] = [[-0.8, -0.8], [0.8, -0.5], [-0.3, 0.8]]
    func inside(_ q: SIMD2<Float>) -> Bool {
        (0..<3).allSatisfy { i in
            let a = p[i], e = p[(i + 1) % 3] - a, w = q - a
            return e.x * w.y - e.y * w.x >= 0
        }
    }
    return made { x, y in
        var n: Float = 0
        for i in 0..<64 {
            let at = SIMD2(Float(x) + (Float(i % 8) + 0.5) / 8, Float(y) + (Float(i / 8) + 0.5) / 8) / Float(GPU.size) * 2 - 1
            n += inside([at.x, -at.y]) ? 1 : 0
        }
        return SIMD3(repeating: n / 64)
    }
}

/// Texel (x, y) of a face of the 4 x 4 cube: which face, and where on it.
func cubeTexel(_ face: Int, _ x: Int, _ y: Int) -> [UInt8] { [UInt8(face * 40 + 20), UInt8(x * 64 + 32), UInt8(y * 64 + 32), 255] }

func expectedCube() -> Picture {
    made { x, y in
        let u = (Float(x) + 0.5) / Float(GPU.size) * 3, v = (Float(y) + 0.5) / Float(GPU.size) * 2
        let s = ((u - floor(u)) * 2 - 1) * 0.9 * 2 + 2, t = ((v - floor(v)) * 2 - 1) * 0.9 * 2 + 2   // in texels, 0 to 4
        if abs(s - s.rounded()) < 0.03 || abs(t - t.rounded()) < 0.03 { return nil }   // on the line between two texels
        let c = cubeTexel(Int(u) + 3 * Int(v), Int(s), Int(t))
        return SIMD3(Float(c[0]), Float(c[1]), Float(c[2])) / 255
    }
}

func stripes(_ x: Int, _ y: Int) -> SIMD3<Float> {
    let on = (x / 16 + y / 16) % 2 == 0
    return on ? SIMD3(0.9, Float(x) / Float(GPU.size), 0.1) : SIMD3(0.1, 0.2, Float(y) / Float(GPU.size))
}

func expectedGlass() -> Picture {
    let size = GPU.size, w: [Float] = [0.2270270270, 0.1945945946, 0.1216216216, 0.0540540541, 0.0162162162]
    let sharp = (0..<size * size).map { stripes($0 % size, $0 / size) }
    func blur(_ from: [SIMD3<Float>], _ dx: Int, _ dy: Int) -> [SIMD3<Float>] {
        (0..<size * size).map { i in
            var sum = SIMD3<Float>.zero
            for k in -4...4 {
                let x = min(max(i % size + dx * k, 0), size - 1), y = min(max(i / size + dy * k, 0), size - 1)
                sum += from[y * size + x] * w[abs(k)]
            }
            return sum
        }
    }
    let soft = blur(blur(sharp, 1, 0), 0, 1)
    return made { x, y in
        let q = size / 4
        if x < q || y < q || x >= 3 * q || y >= 3 * q { return sharp[y * size + x] }
        let bx = size / 2 + (x - size / 2) * 3 / 4, by = size / 2 + (y - size / 2) * 3 / 4
        return soft[by * size + bx] * 0.75 + 0.25
    }
}

// MARK: - The tests

/// The unit sphere cut in rows x columns patches of 4 x 4 squares: 96 points a patch, patch after patch.
func spherePatches(_ rows: Int, _ columns: Int) -> [Float] {
    func point(_ i: Int, _ j: Int) -> [Float] {
        let a = Float(i) / Float(rows * 4) * .pi, b = Float(j) / Float(columns * 4) * 2 * .pi
        return [sin(a) * cos(b), cos(a), sin(a) * sin(b)]
    }
    var out: [Float] = []
    for r in 0..<rows { for c in 0..<columns { for y in 0..<4 { for x in 0..<4 {
        let i = r * 4 + y, j = c * 4 + x
        for (di, dj) in [(0, 0), (1, 0), (0, 1), (0, 1), (1, 0), (1, 1)] { out += point(i + di, j + dj) }
    } } } }
    return out
}

let gpuChecks: [Check] = [
    Check(id: "gpu-degrade", title: "Dégradé", group: .gpu) {
        let expected = expectedGradient()
        return await attempt(expected) {
            let gpu = GPU.shared, pipeline = try gpu.pipeline("full_vertex", "gradient_fragment")
            return judge(try gpu.picture { commands in
                let target = try gpu.texture(GPU.size, .rgba8Unorm), e = try gpu.encoder(commands, gpu.pass(target))
                e.setRenderPipelineState(pipeline)
                e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
                e.endEncoding()
                return target
            }, expected, tolerance: 2)
        }
    },
    Check(id: "gpu-sphere", title: "Sphère en 288 morceaux", group: .gpu) {
        let expected = expectedSphere()
        return await attempt(expected) {
            let gpu = GPU.shared, pipeline = try gpu.pipeline("sphere_vertex", "normal_fragment", depth: true), nearest = try gpu.nearest()
            let points = spherePatches(12, 24), buffer = try gpu.buffer(points.count * 4)
            buffer.contents().copyMemory(from: points, byteCount: points.count * 4)
            return judge(try gpu.picture { commands in
                let target = try gpu.texture(GPU.size, .rgba8Unorm), depth = try gpu.texture(GPU.size, .depth32Float, usage: .renderTarget)
                let e = try gpu.encoder(commands, gpu.pass(target, depth: depth, clear: MTLClearColor(red: 0.1, green: 0.1, blue: 0.1, alpha: 1)))
                e.setRenderPipelineState(pipeline)
                e.setDepthStencilState(nearest)
                for patch in 0..<288 {   // each its own draw, front and back: the nearest must win
                    e.setVertexBuffer(buffer, offset: patch * 96 * 12, index: 0)
                    e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 96)
                }
                e.endEncoding()
                return target
            }, expected, tolerance: 6)
        }
    },
    Check(id: "gpu-msaa", title: "Bords lissés (MSAA 4x)", group: .gpu) {
        let expected = expectedEdges()
        return await attempt(expected) {
            let gpu = GPU.shared
            guard try gpu.ready().0.supportsTextureSampleCount(4) else { throw GPUProblem(text: "le pilote dit ne pas faire 4 échantillons", unsupported: true) }
            let pipeline = try gpu.pipeline("edge_vertex", "white_fragment", samples: 4)
            var outcome = judge(try gpu.picture { commands in
                let many = try gpu.texture(GPU.size, .rgba8Unorm, samples: 4, usage: .renderTarget), target = try gpu.texture(GPU.size, .rgba8Unorm)
                let e = try gpu.encoder(commands, gpu.pass(many, resolve: target, clear: MTLClearColor(red: 0, green: 0, blue: 0, alpha: 1)))
                e.setRenderPipelineState(pipeline)
                e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
                e.endEncoding()
                return target
            }, expected, tolerance: 90)   // four samples against sixty-four; without smoothing an edge is 127 away
            let bytes = outcome.got?.bytes ?? []
            let greys = stride(from: 0, to: bytes.count, by: 4).filter { (30...225).contains(bytes[$0]) }.count
            outcome.detail += ", \(greys) pixels de bord lissés"
            if greys < 200 { outcome.status = .fail }
            return outcome
        }
    },
    Check(id: "gpu-cube", title: "Texture cube", group: .gpu) {
        let expected = expectedCube()
        return await attempt(expected) {
            let gpu = GPU.shared, pipeline = try gpu.pipeline("full_vertex", "cube_fragment")
            let d = MTLTextureDescriptor.textureCubeDescriptor(pixelFormat: .rgba8Unorm, size: 4, mipmapped: false)
            d.storageMode = .shared
            d.usage = .shaderRead
            guard let cube = try gpu.ready().0.makeTexture(descriptor: d) else { throw GPUProblem(text: "texture cube refusée") }
            for face in 0..<6 {
                let texels = (0..<16).flatMap { cubeTexel(face, $0 % 4, $0 / 4) }
                cube.replace(region: MTLRegionMake2D(0, 0, 4, 4), mipmapLevel: 0, slice: face, withBytes: texels, bytesPerRow: 16, bytesPerImage: 64)
            }
            return judge(try gpu.picture { commands in
                let target = try gpu.texture(GPU.size, .rgba8Unorm), e = try gpu.encoder(commands, gpu.pass(target))
                e.setRenderPipelineState(pipeline)
                e.setFragmentTexture(cube, index: 0)
                e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
                e.endEncoding()
                return target
            }, expected, tolerance: 2)
        }
    },
    Check(id: "gpu-verre", title: "Flou et verre", group: .gpu) {
        let expected = await inBackground(expectedGlass)
        return await attempt(expected) {
            let gpu = GPU.shared, size = GPU.size
            let blur = try gpu.pipeline("full_vertex", "blur_fragment", format: .rgba16Float), glass = try gpu.pipeline("full_vertex", "glass_fragment")
            let source = try gpu.texture(size, .rgba8Unorm, usage: .shaderRead)
            source.replace(region: MTLRegionMake2D(0, 0, size, size), mipmapLevel: 0, withBytes: made { stripes($0, $1) }.bytes, bytesPerRow: size * 4)
            return judge(try gpu.picture { commands in
                let across = try gpu.texture(size, .rgba16Float), soft = try gpu.texture(size, .rgba16Float), target = try gpu.texture(size, .rgba8Unorm)
                for (from, to, step) in [(source, across, SIMD2<Int32>(1, 0)), (across, soft, SIMD2<Int32>(0, 1))] {
                    let e = try gpu.encoder(commands, gpu.pass(to))
                    var step = step
                    e.setRenderPipelineState(blur)
                    e.setFragmentTexture(from, index: 0)
                    e.setFragmentBytes(&step, length: 8, index: 0)
                    e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
                    e.endEncoding()
                }
                let e = try gpu.encoder(commands, gpu.pass(target))
                e.setRenderPipelineState(glass)
                e.setFragmentTexture(source, index: 0)
                e.setFragmentTexture(soft, index: 1)
                e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
                e.endEncoding()
                return target
            }, expected, tolerance: 3)
        }
    },
    Check(id: "gpu-calcul", title: "Calcul (compute)", group: .gpu) {
        await attempt {
            let gpu = GPU.shared, (device, queue, library) = try gpu.ready(), n = 1 << 18
            guard let function = library.makeFunction(name: "hash_kernel") else { throw GPUProblem(text: "fonction de calcul refusée") }
            let pipeline: MTLComputePipelineState
            do { pipeline = try device.makeComputePipelineState(function: function) } catch {
                throw GPUProblem(text: "pipeline refusé : \(error.localizedDescription)")
            }
            let a = try gpu.buffer(n * 4), b = try gpu.buffer(n * 4)
            let input = a.contents().bindMemory(to: UInt32.self, capacity: n), output = b.contents().bindMemory(to: UInt32.self, capacity: n)
            for i in 0..<n { (input[i], output[i]) = (UInt32(truncatingIfNeeded: i &* 2654435761), 0) }
            guard let commands = queue.makeCommandBuffer(), let e = commands.makeComputeCommandEncoder() else { throw GPUProblem(text: "passe de calcul refusée") }
            e.setComputePipelineState(pipeline)
            e.setBuffer(a, offset: 0, index: 0)
            e.setBuffer(b, offset: 0, index: 1)
            let group = min(64, pipeline.maxTotalThreadsPerThreadgroup)   // a power of two in every driver seen
            e.dispatchThreadgroups(MTLSize(width: (n + group - 1) / group, height: 1, depth: 1), threadsPerThreadgroup: MTLSize(width: group, height: 1, depth: 1))
            e.endEncoding()
            let t = Date()
            try gpu.finish(commands)
            let ms = Date().timeIntervalSince(t) * 1000
            var bad = 0
            for i in 0..<n {
                var x = input[i] ^ UInt32(i)
                for _ in 0..<16 { x ^= x << 13; x ^= x >> 17; x ^= x << 5 }
                if x != output[i] { bad += 1 }
            }
            return Outcome(bad == 0 ? .pass : .fail, "\(bad) erreur sur \(n) résultats, \(ms.formatted(.number.precision(.fractionLength(1)))) ms")
        }
    },
    Check(id: "gpu-opengl", title: "OpenGL ES 3", group: .gpu) {
        let expected = expectedGradient()
        return await inBackground {
            var why: NSString?
            guard let rows = sys_gles_gradient(Int32(GPU.size), &why) else {
                return Outcome(.unsupported, why as String? ?? "sans raison", expected: expected)
            }
            return judge(Picture(size: GPU.size, bytes: Array(rows)), expected, tolerance: 2)
        }
    },
    Check(id: "gpu-charge", title: "Charge qui monte", group: .gpu) { await LoadScene.run() },
]

// MARK: - The growing load, on the screen

/// 3 s at each number of spheres; stops at the first level under 20 frames a second.
@MainActor
final class LoadScene: NSObject, ObservableObject, MTKViewDelegate {
    static let levels = [1, 2, 4, 6, 8, 10, 12, 14]    // a cube of that many spheres a side
    @Published private(set) var level = 0
    @Published private(set) var lines: [String] = []
    private var finished: ((Outcome) -> Void)?
    let view = MTKView()
    private var pipeline: MTLRenderPipelineState?, depth: MTLDepthStencilState?, points: MTLBuffer?
    private var count = 0
    private var times: [CFTimeInterval] = [], levelBegan = CACurrentMediaTime(), began = CACurrentMediaTime(), failures = 0

    static func run() async -> Outcome {
        let scene = LoadScene()
        do { try scene.prepare() } catch let p as GPUProblem { return Outcome(p.unsupported ? .unsupported : .fail, p.text) } catch {
            return Outcome(.fail, error.localizedDescription)
        }
        LoadCover.shared.scene = scene
        let outcome = await withCheckedContinuation { c in
            scene.finished = { c.resume(returning: $0) }
            scene.watchdog()
        }
        LoadCover.shared.scene = nil
        return outcome
    }

    private func prepare() throws {
        let gpu = GPU.shared
        pipeline = try gpu.pipeline("load_vertex", "load_fragment", depth: true, format: .bgra8Unorm)
        depth = try gpu.nearest()
        let mesh = spherePatches(4, 6), buffer = try gpu.buffer(mesh.count * 4)
        buffer.contents().copyMemory(from: mesh, byteCount: mesh.count * 4)
        (points, count) = (buffer, mesh.count / 3)
        view.device = gpu.device
        view.colorPixelFormat = .bgra8Unorm
        view.depthStencilPixelFormat = .depth32Float
        view.clearColor = MTLClearColor(red: 0.05, green: 0.06, blue: 0.1, alpha: 1)
        view.preferredFramesPerSecond = 60
        view.delegate = self
    }

    /// No frame at all for 10 s: the test ends by itself.
    private func watchdog() {
        Task { [weak self] in
            while let self, self.finished != nil {
                try? await Task.sleep(for: .seconds(2))
                if CACurrentMediaTime() - (self.times.last ?? self.levelBegan) > 10 { self.end(.fail, "aucune image pendant 10 s") }
            }
        }
    }

    private func end(_ status: Status, _ text: String) {
        let done = finished
        finished = nil
        view.isPaused = true
        done?(Outcome(status, ([text] + lines).filter { !$0.isEmpty }.joined(separator: " ; ")))
    }

    func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {}

    func draw(in view: MTKView) {
        guard finished != nil, let pipeline, let depth, let pass = view.currentRenderPassDescriptor, let drawable = view.currentDrawable,
              let commands = GPU.shared.queue?.makeCommandBuffer(), let e = commands.makeRenderCommandEncoder(descriptor: pass) else { return }
        let grid = Self.levels[level], aspect = Float(view.drawableSize.width / max(view.drawableSize.height, 1)), k: Float = 0.62
        let sx = aspect < 1 ? k : k / aspect, sy = aspect < 1 ? k * aspect : k
        // columns of the view matrix, then grid and spin (struct Scene of Shaders.metal)
        var scene: [Float] = [sx, 0, 0, 0, 0, sy, 0, 0, 0, 0, -0.25, 0, 0, 0, 0.5, 1, Float(grid), Float(CACurrentMediaTime() - began), 0, 0]
        e.setRenderPipelineState(pipeline)
        e.setDepthStencilState(depth)
        e.setVertexBuffer(points, offset: 0, index: 0)
        e.setVertexBytes(&scene, length: scene.count * 4, index: 1)
        e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: count, instanceCount: grid * grid * grid)
        e.endEncoding()
        commands.present(drawable)
        commands.addCompletedHandler { [weak self] done in   // the GPU's own pace, not the display link's
            let now = CACurrentMediaTime(), ok = done.status == .completed
            Task { @MainActor in self?.frame(now, ok) }
        }
        commands.commit()
    }

    private func frame(_ now: CFTimeInterval, _ ok: Bool) {
        guard finished != nil else { return }
        times.append(now)
        if !ok { failures += 1 }
        guard now - levelBegan >= 3, times.count > 2 else { return }
        times.sort()
        let settled = Array(times.dropFirst(times.count > 10 ? 3 : 0))   // the first ones pay for the change of level
        let rate = Double(settled.count - 1) / (settled.last! - settled.first!)
        let slowest = zip(settled, settled.dropFirst()).map { $1 - $0 }.max() ?? 0
        let spheres = Self.levels[level] * Self.levels[level] * Self.levels[level]
        lines.append("\(spheres) sphère\(spheres > 1 ? "s" : "") : \(Int(rate.rounded())) images/s, pire \(Int((slowest * 1000).rounded())) ms")
        if failures > 0 { end(.fail, "\(failures) images ratées par le GPU"); return }
        if rate < 20 || level + 1 == Self.levels.count { end(.measured, ""); return }
        level += 1
        times = []
        levelBegan = CACurrentMediaTime()
    }
}

/// Which load scene covers the screen.
@MainActor
final class LoadCover: ObservableObject {
    static let shared = LoadCover()
    @Published var scene: LoadScene?
}

struct LoadView: View {
    @ObservedObject var scene: LoadScene
    var body: some View {
        ZStack(alignment: .topLeading) {
            Wrapped(view: scene.view).ignoresSafeArea()
            VStack(alignment: .leading, spacing: 4) { ForEach(scene.lines, id: \.self) { Text($0) } }
                .font(.footnote.monospacedDigit()).foregroundStyle(.white).padding()
        }
        .background(.black)
    }
}

struct Wrapped: UIViewRepresentable {
    let view: UIView
    func makeUIView(context: Context) -> UIView { view }
    func updateUIView(_ view: UIView, context: Context) {}
}
