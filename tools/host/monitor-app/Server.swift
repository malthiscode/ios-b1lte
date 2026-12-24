// GPU tests of the shape of backboardd's own passes, from a pass log of the phone (boot-hw23: 269 command buffers, 2435
// passes): 164 x 164 side pictures, a main picture of 828 x 1792 with two memoryless colours, glass that reads the main
// picture back in the middle of a frame. Same `workload` version as Perf.swift.
import Metal

private let (wide, high) = (828, 1792)

private func target(_ w: Int, _ h: Int, _ format: MTLPixelFormat = .bgra8Unorm, memoryless: Bool = false) throws -> MTLTexture {
    let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: format, width: w, height: h, mipmapped: false)
    d.usage = memoryless ? .renderTarget : [.renderTarget, .shaderRead]
#if targetEnvironment(macCatalyst)
    d.storageMode = .private   // an Intel Mac has no memoryless textures
#else
    d.storageMode = memoryless ? .memoryless : .private
#endif
    guard let t = try GPU.shared.ready().0.makeTexture(descriptor: d) else { throw GPUProblem(text: "texture refusée") }
    return t
}

/// Draws over its target: nothing kept from before unless `load`.
private func pass(_ commands: MTLCommandBuffer, _ to: MTLTexture, load: MTLLoadAction = .dontCare, _ pipeline: MTLRenderPipelineState,
                  extra: [MTLTexture] = [], _ draw: (MTLRenderCommandEncoder) -> Void) throws {
    let p = MTLRenderPassDescriptor()
    p.colorAttachments[0].texture = to
    p.colorAttachments[0].loadAction = load
    p.colorAttachments[0].clearColor = MTLClearColor(red: 0, green: 0, blue: 0, alpha: 1)
    p.colorAttachments[0].storeAction = .store
    for (i, t) in extra.enumerated() {
        p.colorAttachments[i + 1].texture = t
        p.colorAttachments[i + 1].loadAction = .dontCare
        p.colorAttachments[i + 1].storeAction = .dontCare
    }
    let e = try GPU.shared.encoder(commands, p)
    e.setRenderPipelineState(pipeline)
    draw(e)
    e.endEncoding()
}

/// The texture `from` plus `add`, over `rect` (x, y, width, height, of 1).
private func quad(_ e: MTLRenderCommandEncoder, _ from: MTLTexture, rect: SIMD4<Float> = [0, 0, 1, 1], add: Float = 0) {
    var data: [SIMD4<Float>] = [rect, [add, add, add, 0]]
    e.setVertexBytes(&data, length: 32, index: 0)
    e.setFragmentTexture(from, index: 0)
    e.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
}

/// A texture of 164 x 164 of one colour.
private func plain(_ color: SIMD3<Float>) throws -> MTLTexture {
    let t = try GPU.shared.texture(164, .rgba8Unorm, usage: .shaderRead)
    t.replace(region: MTLRegionMake2D(0, 0, 164, 164), mipmapLevel: 0, withBytes: made(164) { _, _ in color }.bytes, bytesPerRow: 164 * 4)
    return t
}

/// The pipeline of the main picture, whose second and third colours are memoryless.
private func mainPipeline() throws -> MTLRenderPipelineState {
    let (device, _, library) = try GPU.shared.ready(), d = MTLRenderPipelineDescriptor()
    d.vertexFunction = library.makeFunction(name: "quad_vertex")
    d.fragmentFunction = library.makeFunction(name: "main_fragment")
    for (i, f) in [MTLPixelFormat.bgra8Unorm, .rgba16Float, .r32Float].enumerated() { d.colorAttachments[i].pixelFormat = f }
    do { return try device.makeRenderPipelineState(descriptor: d) } catch {
        throw GPUProblem(text: "pipeline refusé : \(error.localizedDescription)")
    }
}

private func extras() throws -> [MTLTexture] {
    [try target(wide, high, .rgba16Float, memoryless: true), try target(wide, high, .r32Float, memoryless: true)]
}

/// The upper left corner of a BGRA picture against `color`.
private func corner(_ size: Int, tolerance: Int, _ color: @escaping (Int, Int) -> SIMD3<Float>?, _ draw: (MTLCommandBuffer) throws -> MTLTexture) throws -> Outcome {
    judge(try GPU.shared.picture(size, draw), made(size) { x, y in color(x, y).map { SIMD3($0.z, $0.y, $0.x) } }, tolerance: tolerance)
}

private let blue: SIMD3<Float> = [0.2, 0.4, 0.8]

private func sidePasses(_ n: Int) -> GPUTest {
    GPUTest(id: "bb-passes-\(n)", title: "\(n) petite\(n > 1 ? "s" : "") image\(n > 1 ? "s" : "") à part", seconds: 3) {
        let pipeline = try GPU.shared.pipeline("quad_vertex", "quad_fragment", format: .bgra8Unorm), source = try plain(blue)
        let targets = try (0..<n).map { _ in try target(164, 164) }
        let frame: GPUTest.Frame = { commands in for t in targets { try pass(commands, t, pipeline) { quad($0, source) } } }
        return (frame, { try corner(164, tolerance: 1, { _, _ in blue }) { try frame($0); return targets[n - 1] } })
    }
}

private func mainPass(_ id: String, _ title: String, full: Bool) -> GPUTest {
    GPUTest(id: id, title: title, seconds: 3) {
        let pipeline = try mainPipeline(), source = try plain(blue), more = try extras(), screen = try target(wide, high)
        guard let first = try GPU.shared.ready().1.makeCommandBuffer() else { throw GPUProblem(text: "commandes refusées") }
        try pass(first, screen, load: .clear, pipeline, extra: more) { _ in }   // what the test loads is known
        try GPU.shared.finish(first)
        let small: SIMD4<Float> = [0, 0, 164 / Float(wide), 164 / Float(high)]
        let frame: GPUTest.Frame = { commands in
            try pass(commands, screen, load: .load, pipeline, extra: more) { e in
                for _ in 0..<(full ? 8 : 1) { quad(e, source, rect: full ? [0, 0, 1, 1] : small) }
            }
        }
        return (frame, { try corner(256, tolerance: 1, { x, y in full || (x < 164 && y < 164) ? blue : .zero }) { try frame($0); return screen } })
    }
}

private func layers(_ n: Int) -> GPUTest {
    GPUTest(id: "bb-couches-\(n)", title: "\(n) couche\(n > 1 ? "s" : "") sur tout l'écran", seconds: 3) {
        let pipeline = try GPU.shared.pipeline("plain_vertex", "color_fragment", format: .bgra8Unorm, blend: true, premultiplied: true)
        let screen = try target(wide, high)
        let layer: (Int) -> SIMD3<Float> = { [$0 % 2 == 0 ? 0.3 : 0.1, 0.2, Float($0) / 16] }   // already times its 0.5 of alpha
        let frame: GPUTest.Frame = { commands in
            try pass(commands, screen, load: .clear, pipeline) { e in
                for i in 0..<n {
                    var c = SIMD4(layer(i), 0.5)
                    e.setFragmentBytes(&c, length: 16, index: 0)
                    e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
                }
            }
        }
        let expected = (0..<n).reduce(SIMD3<Float>.zero) { $0 * 0.5 + layer($1) }
        return (frame, { try corner(256, tolerance: 2, { _, _ in expected }) { try frame($0); return screen } })
    }
}

private func tapBlur(_ id: String, _ title: String, divide: Int) -> GPUTest {
    GPUTest(id: id, title: title, seconds: 3) {
        let pipeline = try GPU.shared.pipeline("full_vertex", "taps_fragment", format: .bgra8Unorm)
        let (w, h) = (wide / divide, high / divide), left: SIMD3<Float> = [0.9, 0.2, 0.4], right: SIMD3<Float> = [0.1, 0.6, 0.8]
        let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba8Unorm, width: w, height: h, mipmapped: false)
        d.usage = .shaderRead
        d.storageMode = .shared
        guard let source = try GPU.shared.ready().0.makeTexture(descriptor: d) else { throw GPUProblem(text: "texture refusée") }
        var bytes: [UInt8] = []
        for _ in 0..<h { for x in 0..<w { let c = x < 96 ? left : right; bytes += [UInt8(c.x * 255), UInt8(c.y * 255), UInt8(c.z * 255), 255] } }
        source.replace(region: MTLRegionMake2D(0, 0, w, h), mipmapLevel: 0, withBytes: bytes, bytesPerRow: w * 4)
        let taps = gaussTaps(), across = try target(w, h), soft = try target(w, h)
        let frame: GPUTest.Frame = { commands in
            for (from, to, step) in [(source, across, SIMD2<Float>(1 / Float(w), 0)), (across, soft, SIMD2<Float>(0, 1 / Float(h)))] {
                try pass(commands, to, pipeline) { e in
                    var data = taps.map { SIMD4<Float>($0.x * step.x, $0.x * step.y, $0.y, 0) }
                    e.setFragmentTexture(from, index: 0)
                    e.setFragmentBytes(&data, length: 14 * 16, index: 0)
                    e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
                }
            }
        }
        // the part of the left colour at a column: the taps that fall on its side of the edge
        let weights = gaussWeights()
        let part = (0..<192).map { x in (-13...13).reduce(Float(0)) { $0 + (x + $1 < 96 ? weights[abs($1)] : 0) } }
        return (frame, { try corner(192, tolerance: 4, { x, _ in right + (left - right) * part[x] }) { try frame($0); return soft } })
    }
}

/// The weights of the middle and of its 13 neighbours on one side; all 27 add up to 1.
func gaussWeights() -> [Float] {
    let w = (0...13).map { Float(exp(-Double($0 * $0) / 50)) }, sum = w[0] + 2 * w[1...].reduce(0, +)
    return w.map { $0 / sum }
}

/// The 14 reads that give the 27 taps: (how far, weight). 26 neighbours are 13 pairs: six a side, and the two next to the middle.
func gaussTaps() -> [SIMD2<Float>] {
    let w = gaussWeights()
    var taps: [SIMD2<Float>] = []
    // from -13 to 13 by pairs, a single one left at the end
    var k = -13
    while k < 13 {
        let a = w[abs(k)], b = w[abs(k + 1)]
        taps.append([Float(k) + b / (a + b), a + b])
        k += 2
    }
    return taps + [[13, w[13]]]
}

let serverTests: [GPUTest] = [1, 8, 16, 32].map(sidePasses) + [
    mainPass("bb-ecran-plein", "Écran entier, 8 images", full: true),
    mainPass("bb-ecran-vide", "Écran entier, presque vide", full: false),
    GPUTest(id: "bb-verre", title: "Verre : 5 allers-retours", seconds: 3) {
        // main picture, its reduction, main picture again reading it, five times: the passes cannot be merged
        let draw = try mainPipeline(), reduce = try GPU.shared.pipeline("quad_vertex", "quad_fragment", format: .bgra8Unorm)
        let source = try plain([0.1, 0.2, 0.3]), more = try extras(), screen = try target(wide, high), small = try target(164, 164), step: Float = 0.1
        let frame: GPUTest.Frame = { commands in
            try pass(commands, screen, load: .clear, draw, extra: more) { quad($0, source) }
            for _ in 0..<5 {
                try pass(commands, small, reduce) { quad($0, screen) }
                try pass(commands, screen, load: .load, draw, extra: more) { quad($0, small, add: step) }
            }
        }
        return (frame, { try corner(256, tolerance: 4, { _, _ in [0.6, 0.7, 0.8] }) { try frame($0); return screen } })
    },
] + [1, 4, 8].map(layers) + [
    tapBlur("bb-flou-quart", "Flou de 27 points, au quart", divide: 4),
    tapBlur("bb-flou-demi", "Flou de 27 points, à la moitié", divide: 2),
    GPUTest(id: "bb-constantes", title: "20 constantes par point", seconds: 3) {
        let pipeline = try GPU.shared.pipeline("full_vertex", "constants_fragment", format: .bgra8Unorm), screen = try target(wide, high)
        let buffer = try GPU.shared.buffer(20 * 16)
        for i in 0..<20 { buffer.contents().storeBytes(of: SIMD4(blue / 20, 0.05), toByteOffset: i * 16, as: SIMD4<Float>.self) }
        let frame: GPUTest.Frame = { commands in
            try pass(commands, screen, pipeline) { e in
                e.setFragmentBuffer(buffer, offset: 0, index: 0)
                e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
            }
        }
        return (frame, { try corner(256, tolerance: 1, { _, _ in blue }) { try frame($0); return screen } })
    },
]
