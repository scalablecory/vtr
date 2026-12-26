"""Trial effects behind Contour's bass curve, each with one knob from 0 to 1, for listening and
for measuring (texture-study.md): FIRST and SECOND are those of the two rounds. At 0 the sound is
Contour's own to the last bit. Research with numpy and scipy, not a library: each works on a
whole recording at once, a frames-by-channels array of float64 where 1 is full scale.
"""

import numpy as np
from scipy import signal

OVER = 8  # how many times the rate at which every curve is computed


def contour(x, rate, bass=0.8):
    """`contour::prepare(rate, {.bass = bass})` for a bass of 0.2 or more, run over x."""
    r1, r3, r4, r7, r10 = 20000, 1600, 36000, 100, 510
    c1, c3, c5 = 1.5e-6, 330e-9, 620e-9
    rb = r10 + 10000 / 32 * 32**bass
    first = r7 * c5 + c1 * (rb + r1) + rb * c5
    second = r7 * c5 * c1 * (rb + r1) + rb * c5 * r1 * c1
    rise, fall = r3 * c3, (r3 + r4) * c3
    over = np.polymul([second, 0, 0], [rise, 1])
    under = np.polymul([second, first, 1], [fall, 1])
    z, p, k = signal.tf2zpk(*signal.bilinear(over, under, rate))
    sos = signal.zpk2sos(z, p, k)
    sos[0, :3] /= abs(signal.sosfreqz(sos, [1000], fs=rate)[1][0])
    return signal.sosfilt(sos, x, axis=0)


def curve(x, shape):
    """shape(x), computed at OVER times the rate and brought back without what lies beyond."""
    frames = len(x)
    out = np.empty_like(x)
    for c in range(x.shape[1]):
        fast = shape(signal.resample(x[:, c], frames * OVER))
        out[:, c] = signal.resample(fast, frames)
    return out


def low(x, hz, rate, order=4):
    return signal.sosfilt(signal.butter(order, hz, fs=rate, output="sos"), x, axis=0)


def high(x, hz, rate, order=2):
    return signal.sosfilt(signal.butter(order, hz, "high", fs=rate, output="sos"), x, axis=0)


# ---- warm: harmonics of the bass alone -----------------------------------------------------

WARM_BELOW, WARM_KNEE, WARM_EVEN, WARM_ODD = 160, 0.3, 1.2, 1.2


def warm_added(y, rate, knob):
    """What a bent curve adds to the bass, and nothing of the voices: twice, four times... the
    pitch from the even half of the curve, three times... from the odd half. Near silence it
    adds nothing; the louder the bass, the larger its part."""

    def bend(u):
        size = np.sqrt(u * u + WARM_KNEE**2)
        even = size - WARM_KNEE  # a rounded |u|
        odd = u * (WARM_KNEE / size - 1)  # what a rounded limit takes away
        return WARM_EVEN * even + WARM_ODD * odd

    made = curve(low(y, WARM_BELOW, rate), bend)
    # The first ones would be mud: the part gets stronger up to 400 Hz.
    return knob * low(high(high(made, 70, rate), 400, rate, 1), 2000, rate, 2)


# ---- grain: noise that the bass lets through -----------------------------------------------

GRAIN_LOUD, GRAIN_SEED = 0.085, 20261226


def grain_added(y, rate, knob):
    """Noise from 150 to 3500 Hz, let through once in each swing of the bass and as loud as that
    swing. Without bass there is none, so it is no hiss."""
    noise = np.random.default_rng(GRAIN_SEED).standard_normal((len(y), y.shape[1] + 1))
    noise = 0.8 * noise[:, :-1] + 0.6 * noise[:, -1:]  # partly the same in both ears
    noise = low(high(noise, 150, rate), 500, rate, 1)  # softer the higher it is
    noise = low(noise, 3500, rate, 2)
    noise /= np.sqrt(np.mean(noise**2))
    gate = low(curve(low(y, WARM_BELOW, rate), lambda u: np.maximum(u, 0)), 1000, rate, 2)
    return knob * GRAIN_LOUD * noise * gate


# ---- pushed: everything through an amplifier that runs out ---------------------------------


def pushed_added(y, rate, knob):
    """All of the music through one soft limit, as in a small amplifier driven too hard by its
    own bass: a deep note leaves less room for all that sounds with it."""
    most = 3.2 * 0.3**knob  # full scale is 1; Contour's loud notes reach 3
    lean = 0.15  # one side gives in sooner, which is what makes even harmonics

    def give(u):
        v = u / most
        bent = np.tanh(v + lean) - np.tanh(lean)
        return most * bent / (1 - np.tanh(lean) ** 2) - u

    return high(curve(y, give), 5, rate)


# ---- punch: a harder beginning and a shorter end -------------------------------------------

PUNCH_AT, PUNCH_WIDE, PUNCH_UP, PUNCH_DOWN = 55, 0.6, 4.5, 12.0


def follow(size, rate, up_ms, down_ms):
    """A needle that rises and falls at two speeds, as `signal_envelope::follower`."""
    up, down = (1 - np.exp(-1000 / (ms * rate)) for ms in (up_ms, down_ms))
    out, level = np.empty_like(size), 0.0
    for i, s in enumerate(size.tolist()):
        level += (up if s > level else down) * (s - level)
        out[i] = level
    return out


def punch_added(y, rate, knob):
    """A band around 55 Hz gets louder where the bass begins and softer where it dies away: a
    fast needle against a slow one, both ears together."""
    wide = 2 * np.pi * PUNCH_AT / rate
    a = np.sin(wide) / (2 * PUNCH_WIDE)
    band = signal.lfilter(
        [a / (1 + a), 0, -a / (1 + a)],
        [1, -2 * np.cos(wide) / (1 + a), (1 - a) / (1 + a)],
        y,
        axis=0,
    )
    size = np.abs(band).max(1)
    fast, slow = follow(size, rate, 3, 60), follow(size, rate, 80, 250)
    apart = 20 * np.log10((fast + 1e-4) / (slow + 1e-4))  # -80 dB: silence moves nothing
    gain = knob * np.clip(1.5 * (apart - 1.5), -PUNCH_DOWN, PUNCH_UP)
    gain = signal.lfilter([1 - np.exp(-1000 / (3 * rate))], [1, -np.exp(-1000 / (3 * rate))], gain)
    return (10 ** (gain / 20) - 1)[:, None] * band


# ---- the second round: warm in two kinds, grain in two, and both as one --------------------
#
# Each adds a part that does not change with the knob but for its size, so that a player can mix
# it in live.


def colored(y, rate, seed, lowest, highest):
    """Noise of size 1 between two pitches, partly the same in both ears."""
    noise = np.random.default_rng(seed).standard_normal((len(y), y.shape[1] + 1))
    noise = low(high(0.8 * noise[:, :-1] + 0.6 * noise[:, -1:], lowest, rate), highest, rate, 2)
    return noise / np.sqrt(np.mean(noise**2))


def round_added(y, rate, knob):
    """Overtones an octave and two above the bass, close to it: the even half of the curve."""
    made = curve(low(y, WARM_BELOW, rate), lambda u: np.sqrt(u * u + 0.3**2) - 0.3)
    return knob * ROUND_LOUD * low(high(made, 60, rate), 350, rate, 2)


def edge_added(y, rate, knob):
    """Overtones at three, five, seven... times the pitch, which reach higher: the odd half."""

    def bend(u):
        return u * (EDGE_KNEE / np.sqrt(u * u + EDGE_KNEE**2) - 1)

    made = high(curve(low(y, WARM_BELOW, rate), bend), 150, rate, 4)  # the bass itself stays
    return knob * EDGE_LOUD * low(high(made, 800, rate, 1), 2500, rate, 2)


def fine_added(y, rate, knob):
    """The first round's grain, 9 dB less of it and otherwise the same."""
    return grain_added(y, rate, 10 ** (-9 / 20) * knob)


def breath_added(y, rate, knob):
    """Dark noise, 120 to 500 Hz, that rises and falls with the bass and not with each swing."""
    size = np.maximum(low(np.abs(low(y, WARM_BELOW, rate)), 10, rate, 2), 0)
    return knob * BREATH_LOUD * colored(y, rate, GRAIN_SEED + 1, 120, 500) * size


def grown_added(y, rate, knob):
    """The first round's warm, twice as much at the most, and a little noise that is as loud as
    those overtones let it be at each moment, in the same range as they."""
    warm = warm_added(y, rate, 2)
    size = np.maximum(low(np.abs(warm), 30, rate, 2), 0)
    return knob * (warm + GROWN_NOISE * colored(y, rate, GRAIN_SEED + 2, 150, 1000) * size)


ROUND_LOUD, EDGE_LOUD, EDGE_KNEE, BREATH_LOUD, GROWN_NOISE = 1.0, 6.0, 0.5, 0.025, 0.06

FIRST = {"warm": warm_added, "grain": grain_added, "pushed": pushed_added, "punch": punch_added}
SECOND = {
    "grown": grown_added,
    "round": round_added,
    "edge": edge_added,
    "breath": breath_added,
    "fine": fine_added,
}
ADDED = FIRST | SECOND


def play(name, y, rate, knob):
    """Contour's sound y with one effect; `together` is punch, then some warm and grain of it."""
    if knob == 0:
        return y.copy()
    if name == "together":
        hit = y + punch_added(y, rate, knob)
        return hit + warm_added(hit, rate, 0.7 * knob) + grain_added(hit, rate, 0.7 * knob)
    return y + ADDED[name](y, rate, knob)
