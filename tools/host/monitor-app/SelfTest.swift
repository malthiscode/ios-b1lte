// The tests' own arithmetic, checked against figures worked out by hand: `-selftest`.
import Foundation

func selfTest() -> Bool {
    var bad = 0
    func check(_ name: String, _ ok: Bool) { if !ok { bad += 1; print("FAIL \(name)") } }

    // 60 a second for one second, then a hole of 40 ms and one of 60
    var times = (0...60).map { Double($0) / 60 }
    times += [1.04, 1.10]
    let pace = Pace(times)!
    check("late images", (pace.over17, pace.over34, pace.over50) == (2, 2, 1))
    check("worst image", abs(pace.worstMs - 60) < 1e-6 && abs(pace.perSecond - 62 / 1.10) < 1e-6)
    check("spread", pace.spread == [0, 60, 0, 0, 1, 1])
    check("no pace from two times", Pace([1, 2]) == nil)

    let d = Durations((1...100).map(Double.init))!
    check("durations", d.mean == 50.5 && d.median == 50 && d.p95 == 95 && d.worst == 100 && Durations([]) == nil)
    check("sweep", sweep(1, 100, 80) == 60 && sweep(0.5, 100, 80) == 50 && sweep(3, 5, 0) == 0)

    let w = gaussWeights(), taps = gaussTaps()
    check("blur weights", taps.count == 14 && abs(taps.reduce(0) { $0 + $1.y } - 1) < 1e-5 && abs(w[0] + 2 * w[1...].reduce(0, +) - 1) < 1e-5)

    // a wrong pixel, and an unchecked one, are told apart
    let grey = made(4) { x, _ in x == 3 ? nil : [0.5, 0.5, 0.5] }
    var wrong = grey
    check("same picture", judge(grey, grey, tolerance: 0).status == .pass && grey.differences(from: grey, tolerance: 0).checked == 12)
    wrong.bytes[12] = 9
    check("unchecked pixel", judge(wrong, grey, tolerance: 0).status == .pass)
    wrong.bytes[0] = 9
    check("wrong pixel", judge(wrong, grey, tolerance: 0).status == .fail)
    check("nothing checked is no success", judge(grey, made(4) { _, _ in nil }, tolerance: 0).status == .fail)

    let secret = "debug=0x8 identity=abc wifi_mac=1 serial=3 tl_console=1"
    check("boot arguments", safeBootArguments(secret) == "debug=0x8 tl_console=1")
    print(bad == 0 ? "self-test: ok" : "self-test: \(bad) wrong")
    return bad == 0
}
