"""A passage of a song through Contour orange and the trial effects of texture.py, as WAV files
of 24 bits to compare by ear: `texture_render.py SONG.f32 FROM NAME OUT`. SONG is raw stereo
float32 at 44,100 a second, FROM the second at which the minute begins. Needs numpy and scipy.

NAME-orange.wav is Contour alone. NAME-<effect>-half and -full have the knob at 0.5 and 1,
NAME-<effect>-half-added and -full-added only what the effect adds, as loud as it is in the
mix. All have the level of `orange` from 900 to 1100 Hz, and one gain for all leaves 1 dB
between the highest peak and full scale. It prints what each file came out as.
"""

import pathlib
import struct
import sys

import numpy as np
from scipy import signal

import texture

RATE, LENGTH = 44100, 60
EFFECTS = (*texture.FIRST, "together")  # the first round; texture_render2.py has the second
HEARD_ALONE = ("grain", "warm", "pushed")
KNOBS = {"half": 0.5, "full": 1}
BANDS = ((20, 45), (45, 80), (80, 140), (140, 300), (300, 600), (900, 1100), (1200, 5000))


def save(path, x):
    whole = np.round(x * (1 << 23)).astype("<i4").tobytes()
    body = np.frombuffer(whole, np.uint8).reshape(-1, 4)[:, :3].tobytes()
    form = struct.pack("<4sIHHIIHH", b"fmt ", 16, 1, 2, RATE, 6 * RATE, 6, 24)
    data = struct.pack("<4sI", b"data", len(body)) + body
    head = struct.pack("<4sI4s", b"RIFF", 4 + len(form) + len(data), b"WAVE")
    path.write_bytes(head + form + data)


def bands(x):
    hz, power = signal.welch(x, RATE, nperseg=1 << 14, axis=0)
    power = power.sum(1)
    return np.array([10 * np.log10(power[(hz >= a) & (hz < b)].sum() + 1e-30) for a, b in BANDS])


def peak(x):
    """The highest point between the samples too."""
    return max(np.abs(signal.resample(x[:, c], 4 * len(x))).max() for c in range(2))


def without_plain_change(y, out):
    """What out has that no equalizer makes of y: `pushed` also turns things down, which would
    drown what is new in it."""
    left = np.empty_like(out)
    for c in range(2):
        _, cross = signal.csd(y[:, c], out[:, c], RATE, nperseg=8192)
        _, own = signal.welch(y[:, c], RATE, nperseg=8192)
        taps = np.roll(np.fft.irfft(cross / (own + 1e-12)), 4096) * np.hanning(8192)
        left[:, c] = out[:, c] - signal.fftconvolve(y[:, c], taps)[4096 : 4096 + len(y)]
    return left


def main(song, begin, name, out):
    every = np.fromfile(song, np.float32).reshape(-1, 2).astype(float)
    x = every[int(begin) * RATE :][: LENGTH * RATE]
    n = np.arange(len(x))
    x *= np.minimum(1, np.minimum(n / (0.05 * RATE), (len(x) - n) / (2.0 * RATE)))[:, None]
    y = texture.contour(x, RATE)
    made, matched = {"orange": y}, {"orange": 0.0}
    middle = bands(y)[5]
    for effect in EFFECTS:
        for word, knob in KNOBS.items():
            z = texture.play(effect, y, RATE, knob)
            key = f"{effect}-{word}"
            matched[key] = middle - bands(z)[5]
            level = 10 ** (matched[key] / 20)
            made[key] = level * z
            if effect in HEARD_ALONE:
                new = without_plain_change(y, z) if effect == "pushed" else z - y
                made[key + "-added"] = level * new
    most = {key: peak(z) for key, z in made.items()}
    gain = 10 ** (-1 / 20) / max(most.values())
    print(f"{name}: one gain for all, {20 * np.log10(gain):.1f} dB. For each: its own match at")
    print("1 kHz, peak in the file, and its bands against orange (dB): " + str(BANDS))
    for key, z in made.items():
        save(pathlib.Path(out) / f"{name}-{key}.wav", gain * z)
        parts = " ".join(f"{v:6.1f}" for v in bands(z) - bands(y))
        own = f"{matched[key]:+5.1f}" if key in matched else "     "
        print(f"  {key:18} {own} {20 * np.log10(gain * most[key]):6.1f} |{parts}")


if __name__ == "__main__":
    main(*sys.argv[1:])
