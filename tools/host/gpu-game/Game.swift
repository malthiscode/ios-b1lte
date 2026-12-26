// The game's rules and the test pictures: no Metal here, so that `-selftest` can check them.
import Foundation
import simd

/// A ship in a corridor: gold rings to take, red cubes to avoid. More rocks to draw at each level.
struct Run {
    static let rocks = [0, 100, 200, 400, 800, 1600, 3200, 6400, 12800], levelSeconds: Float = 10
    struct Thing { var at: SIMD3<Float>, ring: Bool, spin: Float }
    var ship = SIMD2<Float>(0, 0), aim = SIMD2<Float>(0, 0)
    private(set) var things: [Thing] = [], time: Float = 0, travelled: Float = 0, score = 0, lives = 3, level = 0, hurt: Float = 0
    let auto: Bool          // plays by itself and cannot lose: the load test
    private var dice = Dice(42), next: Float = 0

    init(auto: Bool) { self.auto = auto }
    var over: Bool { lives <= 0 }

    mutating func step(_ dt: Float) {
        guard !over else { return }
        time += dt
        level = min(Int(time / Self.levelSeconds), Self.rocks.count - 1)
        let forward = (16 + 2 * Float(level)) * dt
        travelled += forward
        hurt = max(hurt - dt, 0)
        next -= dt
        if next <= 0 {
            next = 0.45 - 0.02 * Float(level)
            things.append(Thing(at: [dice.next() * 3 - 1.5, dice.next() * 3 - 1.2, -70], ring: dice.next() < 0.45, spin: dice.next() * 6))
        }
        if auto, let goal = things.first(where: { $0.ring && $0.at.z < 0 }) { aim = [goal.at.x, goal.at.y] }
        aim = simd_clamp(aim, [-1.5, -1.2], [1.5, 1.8])
        ship += (aim - ship) * min(dt * 10, 1)
        for i in things.indices.reversed() {
            let before = things[i].at.z
            things[i].at.z += forward
            if before < 0, things[i].at.z >= 0, simd_distance(ship, [things[i].at.x, things[i].at.y]) < 0.7 {
                if things[i].ring { score += 10 * (level + 1); things.remove(at: i); continue }
                if !auto, hurt == 0 { lives -= 1; hurt = 1.5 }
            }
            if things[i].at.z > 6 { things.remove(at: i) }
        }
    }

    var picture: Picture {
        var p = Picture()
        (p.rocks, p.travelled, p.time, p.glow) = (Self.rocks[level], travelled, time, 0.8)
        p.eye = [ship.x * 0.5, ship.y * 0.4 + 1.3, 4.2]; p.target = [ship.x * 0.35, ship.y * 0.3, -6]
        let bank = (ship.x - aim.x) * 0.6, blink = hurt > 0 && Int(hurt * 10) % 2 == 0, at = SIMD3(ship.x, ship.y, 0)
        let hull: SIMD3<Float> = blink ? [1, 0.2, 0.2] : [0.75, 0.8, 0.9]
        p.solid[.cube] = [Instance([0, -2.2, -40], 1, [0.03, 0.03, 0.09], .grid, stretch: [30, 0.05, 50]),
                          Instance(at, 0.2, hull, axis: [0, 0, 1], angle: bank, stretch: [0.6, 0.5, 2.2]),
                          Instance(at + [0, 0, 0.15], 0.2, [0.2, 0.45, 0.95], axis: [0, 0, 1], angle: bank, stretch: [2.8, 0.12, 0.8])]
        p.solid[.sphere] = [Instance(at + [0, 0, 0.5], 0.1, [0.4, 1.2, 2.5], .glow), Instance(at + [0, 0.1, -0.1], 0.11, [0.9, 0.95, 1], .mirror)]
        p.solid[.ring] = []
        for t in things {
            if t.ring { p.solid[.ring]!.append(Instance(t.at, 0.45, [2.2, 1.5, 0.3], .glow, axis: [0, 1, 0], angle: time * 2 + t.spin)) }
            else { p.solid[.cube]!.append(Instance(t.at, 0.36, [0.95, 0.15, 0.12], axis: [1, 1, 0.3], angle: time * 1.5 + t.spin)) }
        }
        return p
    }
}

/// A picture whose faults are easy to see, and what must be seen.
struct Test {
    let id, title, expected: String
    let make: (Float) -> Picture
}

let tests = [
    Test(id: "couleurs", title: "Couleurs", expected: "Huit barres : blanc, jaune, cyan, vert, magenta, rouge, bleu, noir. Dégradés lisses, 11 gris, puis des cercles bien ronds.") { t in
        var p = Picture(); p.backdrop = 1; p.time = t; return p
    },
    Test(id: "damier", title: "Texture au loin", expected: "Le damier bleu et blanc devient gris au loin, sans scintiller ni faire de vagues.") { t in
        var p = Picture(); p.time = t; p.eye = [0, 1.5, 5 - t.truncatingRemainder(dividingBy: 8)]; p.target = p.eye + [0, -0.35, -2]
        p.solid[.cube] = [Instance([0, -1, -40], 1, [1, 1, 1], .checker, stretch: [60, 0.1, 60])]; return p
    },
    Test(id: "transparence", title: "Transparence", expected: "Trois disques rouge, vert et bleu. On voit les couleurs se mélanger là où elles se croisent, et la barre blanche derrière.") { t in
        var p = Picture(); p.time = t
        p.solid[.cube] = [Instance([0, 0, -1.6], 0.2, [1, 1, 1], .glow, stretch: [9, 0.6, 0.6])]
        for (k, rgb) in ([[1, 0.05, 0.05], [0.05, 1, 0.05], [0.1, 0.2, 1]] as [SIMD3<Float>]).enumerated() {
            let a = t * 0.5 + Float(k) * 2 * .pi / 3
            p.clear.append(Instance([cos(a) * 0.55, sin(a) * 0.55, Float(k) * 0.02], 0.8, rgb, .glow, stretch: [1, 1, 0.01], alpha: 0.5))
        }
        return p
    },
    Test(id: "profondeur", title: "Profondeur", expected: "Trois anneaux passent les uns dans les autres. Leurs croisements sont nets, sans morceau qui clignote.") { t in
        var p = Picture(); p.time = t
        p.solid[.ring] = [Instance([0, 0, 0], 1.35, [0.95, 0.3, 0.2], axis: [1, 0.2, 0], angle: t * 0.7), Instance([0, 0, 0], 1.35, [0.25, 0.8, 0.35], axis: [0, 1, 0.2], angle: t * 0.7 + 1.6),
                          Instance([0, 0, 0], 1.35, [0.25, 0.45, 1], axis: [0.7, 0.7, 0], angle: t * 0.7 + 0.8)]
        return p
    },
    Test(id: "ombres", title: "Ombres", expected: "Chaque objet pose une ombre douce sur le sol, qui le suit. Pas de rayures sur les faces éclairées.") { t in
        var p = Picture(); p.time = t; p.shadows = true; p.eye = [0, 3.4, 5.2]
        p.solid[.cube] = [Instance([0, -1.1, 0], 1, [0.75, 0.75, 0.72], stretch: [6, 0.1, 6]), Instance([0, -0.2, 0], 0.42, [0.95, 0.6, 0.15], axis: [0.3, 1, 0.2], angle: t)]
        p.solid[.sphere] = [Instance([cos(t) * 1.25, 0.1, sin(t) * 1.25], 0.35, [0.3, 0.55, 1])]
        p.solid[.ring] = [Instance([-cos(t) * 1.25, 0.15, -sin(t) * 1.25], 0.42, [0.9, 0.25, 0.4], angle: t * 2)]
        return p
    },
    Test(id: "reflets", title: "Reflets", expected: "Une boule miroir et un anneau reflètent des murs unis de couleurs différentes, avec des croix blanches. Pas de blocs carrés.") { t in
        var p = Picture(); p.time = t; p.eye = [sin(t * 0.4) * 4, 0.8, cos(t * 0.4) * 4]
        p.solid[.sphere] = [Instance([0, 0, 0], 0.75, [1, 1, 1], .mirror)]
        p.solid[.ring] = [Instance([0, 0, 0], 1.3, [1, 0.85, 0.6], .mirror, axis: [1, 0.3, 0], angle: t * 0.5 + 1.2)]
        return p
    },
    Test(id: "verre", title: "Verre et flou", expected: "Une plaque de verre aux coins ronds : ce qui passe derrière est flou et courbé au bord, sans carrés ni flashs.") { t in
        var p = Picture(); p.time = t; p.glass = true
        for k in 0..<9 {
            let a = Float(k) * 0.7 + t * 0.6
            p.solid[k % 2 == 0 ? .sphere : .cube, default: []].append(Instance([sin(a * 1.3) * 1.2, cos(a) * 1.9, sin(a) * 0.6], 0.3,
                [0.5 + 0.5 * sin(Float(k)), 0.5 + 0.5 * sin(Float(k) + 2), 0.5 + 0.5 * sin(Float(k) + 4)], axis: [1, 1, 0], angle: a))
        }
        return p
    },
    Test(id: "particules", title: "Particules", expected: "Un tourbillon de 40 000 étincelles, orange en bas et bleu en haut. Pas de carrés, pas de trous.") { t in
        var p = Picture(); p.time = t; p.sparks = 40000; p.glow = 0.5; return p
    },
    Test(id: "planete", title: "Planète", expected: "Une planète bien ronde tourne : océans, terres et nuages, un bord bleu lumineux, des étoiles autour.") { t in
        var p = Picture(); p.time = t; p.backdrop = 2; return p
    },
]

/// The rate, the worst wait and the GPU's time of the pictures finished since the last call.
struct Meter {
    private var last: Double?, waits: [Double] = [], gpu: [Double] = []
    mutating func finished(at now: Double, gpu ms: Double) {
        if let last, now > last { waits.append(now - last) }
        last = now
        if ms > 0 { gpu.append(ms) }
    }
    mutating func take() -> (rate: Double, worst: Double, gpu: Double?)? {
        let total = waits.reduce(0, +)
        guard total > 0 else { return nil }
        defer { waits = []; gpu = [] }
        return (Double(waits.count) / total, waits.max()! * 1000, gpu.isEmpty ? nil : gpu.reduce(0, +) / Double(gpu.count))
    }
}

func selfTest() -> Bool {
    var bad = 0
    func check(_ name: String, _ ok: Bool) { if !ok { bad += 1; print("FAIL \(name)") } }
    var auto = Run(auto: true)
    for _ in 0..<(60 * 95) { auto.step(1 / 60) }
    check("the load test goes through every level and never loses", auto.level == Run.rocks.count - 1 && auto.lives == 3 && auto.score > 0)
    check("what is passed is forgotten", auto.things.count < 60)
    var still = Run(auto: false)
    for _ in 0..<(60 * 600) where !still.over { still.step(1 / 60) }
    check("a ship that does not move loses in the end", still.over && still.lives == 0)
    let time = still.time
    still.step(1)
    check("nothing moves after the end", still.time == time)
    var m = Meter()
    check("no pace without pictures", m.take() == nil)
    for t in [0, 0.01, 0.02, 0.05] { m.finished(at: t, gpu: 4) }
    let r = m.take()!
    check("pace", abs(r.rate - 60) < 1e-6 && abs(r.worst - 30) < 1e-6 && r.gpu == 4)
    check("test names differ", Set(tests.map(\.id)).count == tests.count)
    let q = perspective(1, 1, 0.1, 100), near = q * SIMD4(0, 0, -0.1, 1), far = q * SIMD4(0, 0, -100, 1)
    check("depth from 0 to 1", abs(near.z / near.w) < 1e-5 && abs(far.z / far.w - 1) < 1e-4)
    print(bad == 0 ? "self-test: ok" : "self-test: \(bad) wrong")
    return bad == 0
}
