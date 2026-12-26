// Draws a picture (the game's or a test's) into any texture: the screen's, or one read back by `-shot`.
import Metal
import simd

struct SceneData {      // Shaders.metal has the same three
    var view = matrix_identity_float4x4, light = matrix_identity_float4x4
    var eye = SIMD4<Float>(), sun = SIMD4<Float>()
    var how = SIMD4<Float>(), post = SIMD4<Float>(10, 0, 0, 0)
}
struct Instance {
    var place: SIMD4<Float>, turn: SIMD4<Float>, paint: SIMD4<Float>, shape: SIMD4<Float>
    init(_ at: SIMD3<Float>, _ size: Float = 1, _ rgb: SIMD3<Float>, _ kind: Kind = .matte, axis: SIMD3<Float> = [0, 1, 0],
         angle: Float = 0, stretch: SIMD3<Float> = [1, 1, 1], alpha: Float = 1) {
        place = SIMD4(at, size); turn = SIMD4(normalize(axis), angle); paint = SIMD4(rgb, Float(kind.rawValue)); shape = SIMD4(stretch, alpha)
    }
}
enum Kind: Int { case matte, glow, mirror, checker, grid, rock }
enum Shape: Int, CaseIterable { case cube, sphere, ring, rock }      // rock: a sphere of few triangles, for the crowd

/// One picture to draw.
struct Picture {
    var solid: [Shape: [Instance]] = [:]
    var clear: [Instance] = []          // see-through spheres, drawn last in this order
    var rocks = 0, travelled: Float = 0, sparks = 0, backdrop = 0
    var eye: SIMD3<Float> = [0, 0, 5], target: SIMD3<Float> = [0, 0, 0], time: Float = 0
    var glow: Float = 0, glass = false, shadows = false
}

struct Trouble: Error { let text: String }

final class Renderer {
    static let rocksMost = 12800, sparksMost = 40000, flights = 3
    let device: MTLDevice, queue: MTLCommandQueue, samples: Int
    private(set) var refused = false       // the driver gave no encoder for a pass
    private let library: MTLLibrary, solid, clear, backdrop, spark, shadow, bright, blur, final: MTLRenderPipelineState
    private let particles: MTLComputePipelineState, nearest, look, always: MTLDepthStencilState
    private let meshes: [Shape: (MTLBuffer, Int)], rocks: MTLBuffer, sparkBuffer: MTLBuffer, room, checker, shadowMap: MTLTexture
    private var instances: [MTLBuffer?] = Array(repeating: nil, count: flights), turn = 0
    private let free = DispatchSemaphore(value: flights)
    private var wide, depth, sharp, soft, soft2: MTLTexture?

    init(samples: Int = 4) throws {
        self.samples = samples
        guard let device = MTLCreateSystemDefaultDevice(), let queue = device.makeCommandQueue(), let library = device.makeDefaultLibrary()
        else { throw Trouble(text: "Metal ne donne pas de GPU à cette app") }
        (self.device, self.queue, self.library) = (device, queue, library)

        func pipeline(_ v: String, _ f: String?, _ color: MTLPixelFormat, samples: Int = 1, depth: Bool = false, blend: (MTLBlendFactor, MTLBlendFactor)? = nil) throws -> MTLRenderPipelineState {
            let d = MTLRenderPipelineDescriptor()
            d.label = f ?? v
            d.vertexFunction = library.makeFunction(name: v)
            d.fragmentFunction = f.flatMap(library.makeFunction)
            d.colorAttachments[0].pixelFormat = color
            d.rasterSampleCount = samples
            if depth { d.depthAttachmentPixelFormat = .depth32Float }
            if let (from, to) = blend, let c = d.colorAttachments[0] {
                c.isBlendingEnabled = true
                (c.sourceRGBBlendFactor, c.destinationRGBBlendFactor, c.sourceAlphaBlendFactor, c.destinationAlphaBlendFactor) = (from, to, .zero, .one)
            }
            do { return try device.makeRenderPipelineState(descriptor: d) } catch { throw Trouble(text: "\(d.label!) refusé : \(error.localizedDescription)") }
        }
        let hdr = MTLPixelFormat.rgba16Float
        solid = try pipeline("mesh_vertex", "mesh_fragment", hdr, samples: samples, depth: true)
        clear = try pipeline("mesh_vertex", "mesh_fragment", hdr, samples: samples, depth: true, blend: (.sourceAlpha, .oneMinusSourceAlpha))
        backdrop = try pipeline("full_vertex", "backdrop_fragment", hdr, samples: samples, depth: true)
        spark = try pipeline("spark_vertex", "spark_fragment", hdr, samples: samples, depth: true, blend: (.one, .one))
        shadow = try pipeline("shadow_vertex", nil, .invalid, depth: true)
        bright = try pipeline("full_vertex", "bright_fragment", hdr)
        blur = try pipeline("full_vertex", "blur_fragment", hdr)
        final = try pipeline("full_vertex", "final_fragment", .bgra8Unorm)
        guard let kernel = library.makeFunction(name: "particle_kernel") else { throw Trouble(text: "particle_kernel refusé") }
        particles = try device.makeComputePipelineState(function: kernel)

        func depthState(_ f: MTLCompareFunction, _ write: Bool) throws -> MTLDepthStencilState {
            let d = MTLDepthStencilDescriptor()
            (d.depthCompareFunction, d.isDepthWriteEnabled) = (f, write)
            guard let s = device.makeDepthStencilState(descriptor: d) else { throw Trouble(text: "état de profondeur refusé") }
            return s
        }
        nearest = try depthState(.less, true); look = try depthState(.less, false); always = try depthState(.always, false)

        func buffer(_ floats: [Float]) throws -> MTLBuffer {
            guard let b = device.makeBuffer(bytes: floats, length: floats.count * 4) else { throw Trouble(text: "mémoire refusée") }
            return b
        }
        var meshes: [Shape: (MTLBuffer, Int)] = [:]
        for s in Shape.allCases { let m = mesh(s); meshes[s] = (try buffer(m), m.count / 6) }
        self.meshes = meshes

        var dice = Dice(7), all: [Instance] = []
        for _ in 0..<Self.rocksMost {
            let a = dice.next() * 2 * .pi, r = 3.2 + dice.next() * 14, grey = 0.25 + dice.next() * 0.4
            all.append(Instance([cos(a) * r, sin(a) * r * 0.8 + 1, dice.next() * 90], 0.08 + dice.next() * 0.3, [grey * 1.15, grey, grey * 0.9], .rock,
                                axis: [dice.next() - 0.5, dice.next() + 0.1, dice.next() - 0.5], angle: dice.next() * 6, stretch: [1, 0.6 + dice.next() * 0.6, 1]))
        }
        guard let rocks = device.makeBuffer(bytes: all, length: all.count * MemoryLayout<Instance>.stride),
              let sparkBuffer = device.makeBuffer(length: Self.sparksMost * 16, options: .storageModePrivate) else { throw Trouble(text: "mémoire refusée") }
        (self.rocks, self.sparkBuffer) = (rocks, sparkBuffer)

        // the room of the mirrors: each face its colour, a white cross in the middle
        let cube = MTLTextureDescriptor.textureCubeDescriptor(pixelFormat: .rgba8Unorm, size: 64, mipmapped: true)
        let tiles = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba8Unorm, width: 256, height: 256, mipmapped: true)
        let map = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .depth32Float, width: 1024, height: 1024, mipmapped: false)
        (map.usage, map.storageMode) = ([.renderTarget, .shaderRead], .private)
        guard let room = device.makeTexture(descriptor: cube), let checker = device.makeTexture(descriptor: tiles), let shadowMap = device.makeTexture(descriptor: map)
        else { throw Trouble(text: "textures refusées") }
        let faces: [[UInt8]] = [[230, 60, 50], [40, 190, 80], [90, 150, 240], [70, 60, 50], [240, 190, 50], [170, 70, 210]]
        for (f, rgb) in faces.enumerated() {
            var px: [UInt8] = []
            for y in 0..<64 { for x in 0..<64 { px += abs(x - 32) < 3 || abs(y - 32) < 3 ? [255, 255, 255, 255] : rgb + [255] } }
            room.replace(region: MTLRegionMake2D(0, 0, 64, 64), mipmapLevel: 0, slice: f, withBytes: px, bytesPerRow: 256, bytesPerImage: 0)
        }
        var px: [UInt8] = []
        for y in 0..<256 { for x in 0..<256 { px += (x / 32 + y / 32) % 2 == 0 ? [245, 245, 245, 255] : [30, 60, 130, 255] } }
        checker.replace(region: MTLRegionMake2D(0, 0, 256, 256), mipmapLevel: 0, withBytes: px, bytesPerRow: 1024)
        guard let commands = queue.makeCommandBuffer(), let e = commands.makeBlitCommandEncoder() else { throw Trouble(text: "file refusée") }
        e.generateMipmaps(for: room); e.generateMipmaps(for: checker)
        e.endEncoding(); commands.commit()
        (self.room, self.checker, self.shadowMap) = (room, checker, shadowMap)
    }

    private func sized(_ w: Int, _ h: Int) -> Bool {
        if let sharp, sharp.width == w, sharp.height == h { return true }
        func make(_ w: Int, _ h: Int, _ f: MTLPixelFormat = .rgba16Float, samples: Int = 1) -> MTLTexture? {
            let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: f, width: max(w, 1), height: max(h, 1), mipmapped: false)
            if samples > 1 { (d.textureType, d.sampleCount) = (.type2DMultisample, samples) }
            (d.usage, d.storageMode) = (samples > 1 ? .renderTarget : [.renderTarget, .shaderRead], .private)
            return device.makeTexture(descriptor: d)
        }
        wide = make(w, h, samples: samples); depth = make(w, h, .depth32Float, samples: samples); sharp = make(w, h)
        soft = make(w / 4, h / 4); soft2 = make(w / 4, h / 4)
        return wide != nil && depth != nil && sharp != nil && soft != nil && soft2 != nil
    }

    /// Encodes the picture and gives its commands back, to be committed; nil when Metal refuses something.
    func draw(_ p: Picture, into target: MTLTexture) -> MTLCommandBuffer? {
        guard sized(target.width, target.height), let sharp, let soft, let soft2, let commands = queue.makeCommandBuffer() else { return nil }
        free.wait()
        commands.addCompletedHandler { [free] _ in free.signal() }
        turn = (turn + 1) % Self.flights

        let aspect = Float(target.width) / Float(target.height)
        var s = SceneData()
        s.view = perspective(70 * .pi / 180, aspect, 0.1, 120) * looking(p.eye, p.target)
        let sun = normalize(p.shadows ? SIMD3<Float>(0.45, 0.9, -0.4) : [0.45, 0.8, 0.5])     // the shadows fall towards the eye
        s.light = box(4.5, 0.1, 20) * looking(sun * 9, [0, 0, 0])
        s.eye = SIMD4(p.eye, 1); s.sun = SIMD4(sun, 0)
        s.how = [p.time, aspect, p.travelled, Float(p.backdrop)]
        s.post = [p.glass ? 0 : 0.85, p.glow, p.glass ? 1 : 0, p.shadows ? 1 : 0]
        let size = MemoryLayout<SceneData>.stride

        // every instance in one buffer, a shape after the other
        var all: [Instance] = [], ranges: [(Shape, Int, Int)] = []
        for shape in Shape.allCases { if let some = p.solid[shape], !some.isEmpty { ranges.append((shape, all.count, some.count)); all += some } }
        let clearFrom = all.count
        all += p.clear
        let bytes = max(all.count, 1) * MemoryLayout<Instance>.stride
        if (instances[turn]?.length ?? 0) < bytes { instances[turn] = device.makeBuffer(length: bytes * 2) }
        guard let mine = instances[turn] else { commands.commit(); return nil }
        all.withUnsafeBytes { if let from = $0.baseAddress { mine.contents().copyMemory(from: from, byteCount: $0.count) } }

        func meshes(_ e: MTLRenderCommandEncoder, _ shape: Shape, _ buffer: MTLBuffer, _ from: Int, _ count: Int) {
            guard count > 0, let (points, n) = self.meshes[shape] else { return }
            e.setVertexBuffer(points, offset: 0, index: 0)
            e.setVertexBuffer(buffer, offset: from * MemoryLayout<Instance>.stride, index: 2)
            e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: n, instanceCount: count)
        }
        if p.sparks > 0, let e = commands.makeComputeCommandEncoder() {
            e.setComputePipelineState(particles)
            e.setBuffer(sparkBuffer, offset: 0, index: 0); e.setBytes(&s, length: size, index: 1)
            e.dispatchThreads(MTLSize(width: min(p.sparks, Self.sparksMost), height: 1, depth: 1), threadsPerThreadgroup: MTLSize(width: 64, height: 1, depth: 1))
            e.endEncoding()
        }
        if p.shadows {
            let d = MTLRenderPassDescriptor()
            (d.depthAttachment.texture, d.depthAttachment.loadAction, d.depthAttachment.storeAction, d.depthAttachment.clearDepth) = (shadowMap, .clear, .store, 1)
            if let e = commands.makeRenderCommandEncoder(descriptor: d) {
                e.setRenderPipelineState(shadow); e.setDepthStencilState(nearest); e.setVertexBytes(&s, length: size, index: 1)
                for (shape, from, count) in ranges { meshes(e, shape, mine, from, count) }
                e.endEncoding()
            }
        }
        let d = MTLRenderPassDescriptor()
        (d.colorAttachments[0].texture, d.colorAttachments[0].resolveTexture) = samples > 1 ? (wide, sharp) : (sharp, nil)
        (d.colorAttachments[0].loadAction, d.colorAttachments[0].storeAction) = (.dontCare, samples > 1 ? .multisampleResolve : .store)
        (d.depthAttachment.texture, d.depthAttachment.loadAction, d.depthAttachment.storeAction, d.depthAttachment.clearDepth) = (depth, .clear, .dontCare, 1)
        if let e = commands.makeRenderCommandEncoder(descriptor: d) {
            e.setVertexBytes(&s, length: size, index: 1); e.setFragmentBytes(&s, length: size, index: 1)
            e.setFragmentTextures([shadowMap, room, checker], range: 0..<3)
            e.setRenderPipelineState(backdrop); e.setDepthStencilState(always)
            e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
            e.setRenderPipelineState(solid); e.setDepthStencilState(nearest)
            for (shape, from, count) in ranges { meshes(e, shape, mine, from, count) }
            meshes(e, .rock, rocks, 0, min(p.rocks, Self.rocksMost))
            e.setDepthStencilState(look)
            if !p.clear.isEmpty { e.setRenderPipelineState(clear); meshes(e, .sphere, mine, clearFrom, p.clear.count) }
            if p.sparks > 0 {
                e.setRenderPipelineState(spark); e.setVertexBuffer(sparkBuffer, offset: 0, index: 0)
                e.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4, instanceCount: min(p.sparks, Self.sparksMost))
            }
            e.endEncoding()
        } else { refused = true }
        func full(_ to: MTLTexture, _ state: MTLRenderPipelineState, _ from: [MTLTexture], step: SIMD2<Float>? = nil) {
            let d = MTLRenderPassDescriptor()
            (d.colorAttachments[0].texture, d.colorAttachments[0].loadAction, d.colorAttachments[0].storeAction) = (to, .dontCare, .store)
            guard let e = commands.makeRenderCommandEncoder(descriptor: d) else { refused = true; return }
            e.setRenderPipelineState(state)
            e.setFragmentTextures(from, range: 0..<from.count); e.setFragmentBytes(&s, length: size, index: 1)
            if var step { e.setFragmentBytes(&step, length: 8, index: 0) }
            e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
            e.endEncoding()
        }
        full(soft, bright, [sharp])
        full(soft2, blur, [soft], step: [1 / Float(soft.width), 0])
        full(soft, blur, [soft2], step: [0, 1 / Float(soft.height)])
        full(target, final, [sharp, soft])
        return commands
    }
}

/// Numbers that are the same at each run (a linear congruential generator).
struct Dice {
    private var state: UInt64
    init(_ seed: UInt64) { state = seed }
    mutating func next() -> Float {
        state = state &* 6364136223846793005 &+ 1442695040888963407
        return Float(state >> 40) / Float(1 << 24)
    }
}

// triangles: position then normal
func mesh(_ s: Shape) -> [Float] {
    func grid(_ nu: Int, _ nv: Int, _ f: (Float, Float) -> (SIMD3<Float>, SIMD3<Float>)) -> [Float] {
        var out: [Float] = []
        for i in 0..<nu { for j in 0..<nv {
            for (a, b) in [(0, 0), (1, 0), (1, 1), (0, 0), (1, 1), (0, 1)] {
                let (p, n) = f(Float(i + a) / Float(nu), Float(j + b) / Float(nv))
                out += [p.x, p.y, p.z, n.x, n.y, n.z]
            }
        } }
        return out
    }
    switch s {
    case .sphere, .rock:
        return grid(s == .rock ? 20 : 64, s == .rock ? 12 : 32) { u, v in
            let n = SIMD3<Float>(sin(v * .pi) * cos(u * 2 * .pi), cos(v * .pi), sin(v * .pi) * sin(u * 2 * .pi))
            return (n, n)
        }
    case .ring:
        return grid(64, 24) { u, v in
            let a = u * 2 * .pi, b = v * 2 * .pi, n = SIMD3<Float>(cos(a) * cos(b), sin(a) * cos(b), sin(b))
            return (SIMD3(cos(a), sin(a), 0) * 0.75 + n * 0.25, n)
        }
    case .cube:
        var out: [Float] = []
        for axis in 0..<3 { for side: Float in [-1, 1] {
            for (a, b) in [(-1, -1), (1, -1), (1, 1), (-1, -1), (1, 1), (-1, 1)] as [(Float, Float)] {
                var p = SIMD3<Float>(), n = SIMD3<Float>()
                p[axis] = side; p[(axis + 1) % 3] = a; p[(axis + 2) % 3] = b; n[axis] = side
                out += [p.x, p.y, p.z, n.x, n.y, n.z]
            }
        } }
        return out
    }
}

func perspective(_ fovy: Float, _ aspect: Float, _ near: Float, _ far: Float) -> float4x4 {
    let y = 1 / tan(fovy / 2), z = far / (near - far)
    return float4x4([y / aspect, 0, 0, 0], [0, y, 0, 0], [0, 0, z, -1], [0, 0, z * near, 0])
}
func box(_ half: Float, _ near: Float, _ far: Float) -> float4x4 {
    float4x4([1 / half, 0, 0, 0], [0, 1 / half, 0, 0], [0, 0, 1 / (near - far), 0], [0, 0, near / (near - far), 1])
}
func looking(_ eye: SIMD3<Float>, _ at: SIMD3<Float>) -> float4x4 {
    let z = normalize(eye - at), x = normalize(cross([0, 1, 0], z)), y = cross(z, x)
    return float4x4([x.x, y.x, z.x, 0], [x.y, y.y, z.y, 0], [x.z, y.z, z.z, 0], [-dot(x, eye), -dot(y, eye), -dot(z, eye), 1])
}
