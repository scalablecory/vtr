"""What the trial effects of texture.py do to tones, bursts and silence:
`python3 research/projects/smartvektor/texture_measure.py`. Needs numpy and scipy; half a
minute. The tables of texture-study.md are from it. Levels are at the effect's input, behind
Contour; 0 dB is a sine that touches full scale, and `orange` gives a loud song +11.
"""

import numpy as np

import texture

RATE, SECONDS = 48000, 2  # a tone of whole hertz repeats in each second
TIME = np.arange(RATE * SECONDS) / RATE
NAMES = tuple(texture.ADDED)


def tone(hz, db):
    return 10 ** (db / 20) * np.sin(2 * np.pi * hz * TIME)


def db(x):
    return 20 * np.log10(np.maximum(x, 1e-12))


def lines(x):
    """The size of each whole hertz in the last second."""
    return np.abs(np.fft.rfft(x[-RATE:, 0])) / (RATE / 2)


def run(name, x, knob, rate=RATE):
    return texture.play(name, x[:, None], rate, knob)


def rms(x):
    return np.sqrt(np.mean(x**2))


def knob_at_zero():
    noise = np.random.default_rng(1).standard_normal((RATE, 2))
    same = all(
        texture.play(name, noise, RATE, 0).tobytes() == noise.tobytes()
        for name in (*NAMES, "together")
    )
    print(f"Knob at 0 gives Contour's own bits: {same}")
    apart = [
        np.abs(part(noise, RATE, 0.3) - 0.3 * part(noise, RATE, 1)).max()
        for part in texture.SECOND.values()
    ]
    print(f"Second round, a knob of 0.3 against 0.3 of the part at 1: {max(apart):.0e} apart")


def harmonics():
    print("\nHarmonics of a 50 Hz tone against it, dB (2nd to 6th, 10th), and the tone's change")
    for name in ("warm", "pushed", "round", "edge"):
        for knob in (0.5, 1):
            for level in (-30, -20, -10, 0, 10):
                got = lines(run(name, tone(50, level), knob))
                over = db(got[[100, 150, 200, 250, 300, 500]] / got[50])
                parts = " ".join(f"{v:6.0f}" for v in over)
                change = db(got[50]) - level
                print(f"  {name:6} {knob} at {level:+3} dB: {parts}  tone {change:+.1f}")


def between():
    print("\n50 Hz at +10 dB with 3000 Hz at -12: the lines beside 3000 Hz against it, dB")
    for name in NAMES:
        for knob in (0.5, 1):
            got = lines(run(name, tone(50, 10) + tone(3000, -12), knob))
            beside = [np.hypot(got[3000 - n], got[3000 + n]) for n in (50, 100, 150)]
            parts = " ".join(f"{v:6.0f}" for v in db(np.array(beside) / got[3000]))
            print(f"  {name:6} {knob}: {parts}  3000 Hz itself {db(got[3000]) + 12:+.1f}")


def folded():
    print("\nWhat folds back, against the highest peak, dB: curves at 1 and at 8 times the rate")
    inputs = {
        "50 Hz at +10": tone(50, 10),
        "50 Hz at +10, 9001 Hz at 0": tone(50, 10) + tone(9001, 0),
        "15013 Hz at 0": tone(15013, 0),
    }
    for name in ("warm", "grain", "pushed", *texture.SECOND):
        for what, x in inputs.items():
            made = {}
            for over in (1, 8, 64):
                texture.OVER = over
                made[over] = run(name, x, 1)
            texture.OVER = 8
            worst = [db(lines(made[n] - made[64]).max() / np.abs(x).max()) for n in (1, 8)]
            print(f"  {name:6} {what:27}: {worst[0]:6.0f} {worst[1]:6.0f}")


def noise():
    print("\nNoise at 1 against the bass that makes it, dB, at -60 to +10 dB; with 1000 Hz at 0")
    print("and no bass, dB full scale; and how its power moves, 15 to 200 Hz against slower")
    for name in ("grain", "fine", "breath"):
        parts = []
        for level in (-60, -40, -20, 0, 10):
            x = tone(50, level)
            parts.append(f"{db(rms(run(name, x, 1)[:, 0] - x) / rms(x)):6.1f}")
        x = tone(1000, 0)
        none = db(rms(run(name, x, 1)[:, 0] - x))
        power = (run(name, tone(50, 0), 1)[:, 0] - tone(50, 0)) ** 2
        swing = np.abs(np.fft.rfft(power[-RATE:] / power[-RATE:].mean())) / (RATE / 2)
        slow, fast = (np.sqrt((swing[a:b] ** 2).sum() / 2) for a, b in ((1, 15), (15, 201)))
        moves = f"moves {fast:.2f} against {slow:.2f}"
        print(f"  {name:6} {' '.join(parts)}  none {none:6.1f}  {moves}")
    print("  silence in:", {n: float(np.abs(run(n, 0 * x, 1)).max()) for n in NAMES})


def bursts():
    print("\nPunch: a 55 Hz burst that begins at once and dies away by 20 dB in 0.3 s")
    x = np.where(TIME < 0.5, 0, tone(55, 0) * 10 ** (-(TIME - 0.5) / 0.3))
    for knob in (0, 0.5, 1):
        y = run("punch", x, knob)[:, 0]
        cycles = np.abs(y[RATE // 2 :][: RATE // 2]).reshape(-1, RATE // 50).max(1)
        gone = 20 * (np.argmax(cycles < cycles[0] / 10))
        top = db(np.abs(y).max())
        print(f"  {knob}: top {top:+.1f} dB, 20 dB below its beginning in {gone} ms")
    for hz in (30, 55, 100):
        got = lines(run("punch", tone(hz, 0), 1))
        rest = db(np.sqrt((got**2).sum() - got[hz] ** 2) / got[hz])
        print(f"  steady {hz} Hz: {db(got[hz]):+.1f} dB, what else is there {rest:.0f} dB")


def rates():
    print("\n50 Hz at 0 dB at other rates: 2nd to 4th harmonic of warm at 1, dB, and what folds")
    print("back, against the tone, when its curve has no higher rate of its own")
    for rate in (10000, 44100, 96000, 192000):
        x = np.sin(2 * np.pi * 50 * np.arange(2 * rate) / rate)
        made = []
        for texture.OVER in (1, 8):
            made.append(np.fft.rfft(run("warm", x, 1, rate)[-rate:, 0]))
        got = np.abs(made[1])
        parts = " ".join(f"{v:6.1f}" for v in db(got[[100, 150, 200]] / got[50]))
        print(f"  {rate:6}: {parts}  {db(np.abs(made[0] - made[1]).max() / got[50]):6.0f}")


if __name__ == "__main__":
    knob_at_zero()
    harmonics()
    between()
    folded()
    noise()
    bursts()
    rates()
