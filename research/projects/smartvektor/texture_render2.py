"""The second round of texture trials, to be mixed live: `texture_render2.py SONG.f32 FROM NAME
OUT`, as texture_render.py. NAME-orange.wav is Contour alone and NAME-<effect>.wav what the
effect adds with its knob at 1. For a knob k a player plays e(k) * (orange + k * effect), where
e(k) = 1 / sqrt(1 + 2 * k * c + k * k * a) keeps the level of 900 to 1100 Hz; NAME.json has c
and a. One gain for all leaves 1 dB above the highest peak at any knob, and for the added part.
"""

import json
import pathlib
import sys

import numpy as np
from scipy import signal

import texture
from texture_render import LENGTH, RATE, bands, peak, save

KNOBS = (0.25, 0.5, 0.75, 1)


def middle(x, y):
    """What x and y have in common from 900 to 1100 Hz."""
    hz, power = signal.csd(x, y, RATE, nperseg=1 << 14, axis=0)
    return power[(hz >= 900) & (hz < 1100)].real.sum()


def above(y, added):
    """The share of 23 ms moments in which the added part is louder than the music, from 150 Hz
    in five octaves."""
    hz, _, one = signal.stft(y.mean(1), RATE, nperseg=2048, noverlap=1024)
    _, _, two = signal.stft(added.mean(1), RATE, nperseg=2048, noverlap=1024)
    shares = []
    for octave in range(5):
        of = (hz >= 150 * 2**octave) & (hz < 300 * 2**octave)
        louder = (np.abs(two[of]) ** 2).sum(0) > (np.abs(one[of]) ** 2).sum(0) + 1e-9
        shares.append(louder.mean())
    return " ".join(f"{v:.2f}" for v in shares)


def main(song, begin, name, out):
    every = np.fromfile(song, np.float32).reshape(-1, 2).astype(float)
    x = every[int(begin) * RATE :][: LENGTH * RATE]
    n = np.arange(len(x))
    x *= np.minimum(1, np.minimum(n / (0.05 * RATE), (len(x) - n) / (2.0 * RATE)))[:, None]
    y = texture.contour(x, RATE)
    for effect in ("warm", "grain"):
        louder = above(y, texture.FIRST[effect](y, RATE, 1))
        print(f"{name} {effect:7} of the first round, louder than the music: {louder}")
    parts, match, highest = {}, {}, {"orange": peak(y)}
    for effect, part in texture.SECOND.items():
        parts[effect] = part(y, RATE, 1)
        own = middle(y, y)
        c, a = middle(y, parts[effect]) / own, middle(parts[effect], parts[effect]) / own
        match[effect] = {"c": c, "a": a}
        most = [peak(parts[effect])]
        for k in KNOBS:
            mix = (y + k * parts[effect]) / np.sqrt(1 + 2 * k * c + k * k * a)
            most.append(peak(mix))
        off = bands(mix)[5] - bands(y)[5]
        highest[effect] = max(most)
        change = -10 * np.log10(1 + 2 * c + a)
        print(f"{name} {effect:7} its match at 1: {change:+.1f} dB, then {off:+.4f} dB apart")
        shown = " ".join(f"{v:6.1f}" for v in bands(parts[effect]) - bands(y))
        whole = " ".join(f"{v:5.1f}" for v in bands(mix) - bands(y))
        rise = 20 * np.log10(most[-1] / highest["orange"])
        print(f"  added by band {shown} | mix {whole} | peak {rise:+.1f}")
        print(f"  louder than the music in a share of moments: {above(y, parts[effect])}")
    gain = 10 ** (-1 / 20) / max(highest.values())
    print(f"{name}: one gain for all, {20 * np.log10(gain):.1f} dB")
    folder = pathlib.Path(out)
    save(folder / f"{name}-orange.wav", gain * y)
    for effect, part in parts.items():
        save(folder / f"{name}-{effect}.wav", gain * part)
    (folder / f"{name}.json").write_text(json.dumps(match))


if __name__ == "__main__":
    main(*sys.argv[1:])
