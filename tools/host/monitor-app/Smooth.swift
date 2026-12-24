// Smoothness: ordinary views moved by the app itself for ten seconds, drawn by CoreAnimation and backboardd as the system's
// own are. What reaches the screen is counted by the kernel (kern.redwood.b2l_fb_swaps); the app's display link only says
// when the app had its turn. The movement follows the clock, so it covers the same way whatever the speed.
import UIKit

/// Reads the kernel's count of shown images every millisecond, from a thread of its own.
private final class ScreenWatch {
    private let lock = NSLock()
    private var running = true, times: [Double] = []
    static var available: Bool { (sys_number("kern.redwood.b2l_fb_swaps")?.int64Value ?? 0) != 0 }

    init() {
        Thread { [self] in
            var last = sys_number("kern.redwood.b2l_fb_swaps")
            while lock.withLock({ running }) {
                usleep(1000)
                let n = sys_number("kern.redwood.b2l_fb_swaps"), t = CACurrentMediaTime()
                if let n, let old = last, n != old {   // (two images within a millisecond count as two)
                    let more = Int(UInt32(truncatingIfNeeded: n.int64Value) &- UInt32(truncatingIfNeeded: old.int64Value))
                    lock.withLock { times += Array(repeating: t, count: min(more, 8)) }
                }
                last = n
            }
        }.start()
    }
    func stop() -> [Double] { lock.withLock { running = false; return times } }
}

/// Ten seconds of `move`, called with the seconds gone at each beat of the display.
@MainActor
final class Mover: NSObject {
    private var link: CADisplayLink?, began = 0.0, beats: [Double] = [], move: (Double) -> Void = { _ in }
    private var done: CheckedContinuation<[Double], Never>?
    static let seconds = 10.0

    func run(_ move: @escaping (Double) -> Void) async -> [Double] {
        self.move = move
        return await withCheckedContinuation { c in
            done = c
            began = CACurrentMediaTime()
            link = CADisplayLink(target: self, selector: #selector(beat))
            link!.preferredFrameRateRange = CAFrameRateRange(minimum: 60, maximum: 60, preferred: 60)
            link!.add(to: .main, forMode: .common)
        }
    }

    @objc private func beat() {
        let t = CACurrentMediaTime()
        beats.append(t)
        if t - began < Self.seconds { move(t - began); return }
        link?.invalidate()
        done?.resume(returning: beats)
        done = nil
    }
}

/// Back and forth between 0 and `length` at `speed` points a second.
func sweep(_ t: Double, _ speed: Double, _ length: Double) -> Double {
    guard length > 0 else { return 0 }
    let way = (t * speed).truncatingRemainder(dividingBy: 2 * length)
    return way < length ? way : 2 * length - way
}

// MARK: - The two scenes

/// A list like the one of Réglages: 300 rows with a coloured icon, a title and a line under it.
final class ListScene: UITableViewController {
    private static let names = ["Wi-Fi", "Bluetooth", "Batterie", "Général", "Accessibilité", "Appareil photo", "Écran", "Fond d'écran", "Recherche", "Sons"]
    private static let icons = ["wifi", "dot.radiowaves.right", "battery.75", "gear", "figure", "camera.fill", "sun.max.fill", "photo", "magnifyingglass", "speaker.wave.2.fill"]
    private static let colors: [UIColor] = [.systemBlue, .systemIndigo, .systemGreen, .systemGray, .systemTeal, .systemBrown, .systemOrange, .systemCyan, .systemPurple, .systemPink]

    override func viewDidLoad() {
        super.viewDidLoad()
        tableView.register(UITableViewCell.self, forCellReuseIdentifier: "row")
        tableView.rowHeight = 60
        tableView.isUserInteractionEnabled = false
    }
    override func tableView(_ tableView: UITableView, numberOfRowsInSection section: Int) -> Int { 300 }
    override func tableView(_ tableView: UITableView, cellForRowAt i: IndexPath) -> UITableViewCell {
        let cell = tableView.dequeueReusableCell(withIdentifier: "row", for: i), k = i.row % 10
        var c = cell.defaultContentConfiguration()
        c.text = Self.names[k]
        c.secondaryText = "Ligne \(i.row + 1) du test de défilement"
        c.image = UIImage(systemName: Self.icons[k])
        c.imageProperties.tintColor = Self.colors[k]
        c.imageProperties.reservedLayoutSize = CGSize(width: 32, height: 32)
        cell.contentConfiguration = c
        cell.accessoryType = .disclosureIndicator
        return cell
    }
    func move(_ t: Double) {
        tableView.contentOffset.y = sweep(t, 1500, tableView.contentSize.height - tableView.bounds.height)
    }
}

/// Twelve panes of glass and two blurred bars over a coloured picture that slides under them.
final class GlassScene: UIViewController {
    private let back = UIView(), panes = UIView()

    override func viewDidLoad() {
        super.viewDidLoad()
        view.backgroundColor = .black
        view.isUserInteractionEnabled = false
        let size = view.bounds.size, colors: [UIColor] = [.systemRed, .systemYellow, .systemGreen, .systemBlue, .systemPurple, .systemOrange]
        for i in 0..<60 {
            let v = UIView(frame: CGRect(x: CGFloat(i % 4) * size.width / 4, y: CGFloat(i / 4) * 110, width: size.width / 4 - 6, height: 104))
            v.backgroundColor = colors[(i * 5 + i / 4) % 6]
            v.layer.cornerRadius = CGFloat(i % 3) * 20
            back.addSubview(v)
        }
        view.addSubview(back)
        view.addSubview(panes)
        for i in 0..<12 {
            let glass = UIVisualEffectView(effect: UIGlassEffect(style: .regular))
            glass.cornerConfiguration = .corners(radius: 26)
            glass.frame = CGRect(x: 16 + CGFloat(i % 3) * (size.width - 32) / 3, y: 110 + CGFloat(i / 3) * 130, width: (size.width - 32) / 3 - 10, height: 110)
            let label = UILabel(frame: glass.bounds)
            label.text = "Verre \(i + 1)"
            label.textAlignment = .center
            glass.contentView.addSubview(label)
            panes.addSubview(glass)
        }
        for (i, y) in [0, size.height - 90].enumerated() {
            let bar = UIVisualEffectView(effect: UIBlurEffect(style: i == 0 ? .systemMaterial : .systemUltraThinMaterial))
            bar.frame = CGRect(x: 0, y: y, width: size.width, height: 90)
            view.addSubview(bar)
        }
    }

    func move(_ t: Double) {
        back.transform = CGAffineTransform(translationX: 0, y: -sweep(t, 400, 700))
        for (i, pane) in panes.subviews.enumerated() {
            pane.transform = CGAffineTransform(translationX: 10 * sin(t * 2 + Double(i)), y: 14 * cos(t * 1.5 + Double(i)))
        }
    }
}

// MARK: - Measuring them

@MainActor
private func smooth(_ id: String, _ title: String, _ scene: UIViewController, _ move: @escaping (Double) -> Void) async -> Measure {
    var m = Measure(id: id, title: title, status: .measured)
    guard let window = mainWindow, var top = window.rootViewController else {
        return Measure(id: id, title: title, status: .fail, note: "pas de fenêtre")
    }
    while let next = top.presentedViewController { top = next }
    m.before = await inBackground { Condition.now() }
    scene.modalPresentationStyle = .fullScreen
    scene.loadViewIfNeeded()
    await withCheckedContinuation { c in top.present(scene, animated: false) { c.resume() } }
    try? await Task.sleep(for: .seconds(1))   // the first drawing does not count
    let watch = ScreenWatch.available ? ScreenWatch() : nil, cpu = processorSeconds()
    let beats = await Mover().run(move)
    // at rest backboardd draws every 100 ms or so: what it shows before the first moving images is not a stall
    let moving = (beats.first ?? 0) + 0.05
    m.screen = Pace((watch?.stop() ?? []).filter { $0 >= moving })
    m.app = Pace(beats)
    m.processorMs = beats.isEmpty ? nil : (processorSeconds() - cpu) * 1000 / Double(beats.count)
    if watch != nil, m.screen == nil { m.note = "le noyau n'a compté aucune image pendant le mouvement" }
    if watch == nil { m.note = "images à l'écran non disponibles : ce noyau ne les compte pas pour les apps ; ses lignes « fps: » vont sur la console USB" }
    if m.app == nil { (m.status, m.note) = (.fail, "iOS n'a pas donné le rythme de l'écran") }
    if let directory = snapshotDirectory { snapshot(window, to: "\(directory)/\(id).png") }
    await withCheckedContinuation { c in scene.dismiss(animated: false) { c.resume() } }
    m.after = await inBackground { Condition.now() }
    return m
}

@MainActor
let smoothTests: [(id: String, title: String, run: () async -> Measure)] = [
    ("defilement", "Défilement d'une liste", { let s = ListScene(style: .insetGrouped); return await smooth("defilement", "Défilement d'une liste", s, s.move) }),
    ("verre", "Verre et flou", { let s = GlassScene(); s.view.frame = mainWindow?.bounds ?? .zero; return await smooth("verre", "Verre et flou", s, s.move) }),
]
