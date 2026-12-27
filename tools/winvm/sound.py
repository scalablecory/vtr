#!/usr/bin/env python3
"""Tones into WAV files, and how loud a tone is in a recording.

    python3 -I tools/winvm/wave.py RECORDING.wav HERTZ...

The recording comes out of the virtual machine, so nothing in it is believed: a header that is
wrong is refused, and a recording that was cut off is read as far as it goes. 16-bit whole
numbers only. A level is in dB of full scale: a sine that reaches full scale has 0 dB.
"""
import array
import math
from pathlib import Path
import struct
import sys

WINDOW_S = 0.1
MOST_BYTES = 200 << 20  # 18 minutes of stereo
SILENT = -120.0


class NoSound(Exception):
    """The file is not a recording that can be read."""


def tone(path, hertz, decibels, seconds, rate=48000, channels=2, only=None, struck=False):
    """A sine with 10 ms of fade at both ends. `only` is the one channel that has it. `struck`: a
    note that is struck each half second and dies away, as of a bass drum."""
    top = 32767 * 10 ** (decibels / 20)
    count = round(seconds * rate)
    fade = rate // 100
    samples = array.array('h')
    for at in range(count):
        if struck:
            at %= rate // 2
            shape = math.exp(-6 * at / rate)
        else:
            shape = min(1.0, at / fade, (count - 1 - at) / fade)
        value = round(top * shape * math.sin(2 * math.pi * hertz * at / rate))
        samples.extend(value if only in (None, channel) else 0 for channel in range(channels))
    _write(path, samples, rate, channels)


def evening(path, voice, beat, rate=48000):
    """A song in small: a voice on the left for 20 seconds, with a loud note on the right that is
    struck each half second from the third second on; a pause of 3 seconds; and the voice alone
    again for 4. `voice` and `beat` are (hertz, decibels)."""
    samples = array.array('h', bytes(4 * 27 * rate))
    for left in range(len(samples) // 2):
        second = left / rate
        if second < 20 or second >= 23:
            samples[2 * left] = round(32767 * 10 ** (voice[1] / 20) * math.sin(
                2 * math.pi * voice[0] * left / rate))
        if 2 <= second < 20:
            at = left % (rate // 2)
            samples[2 * left + 1] = round(32767 * 10 ** (beat[1] / 20) * math.exp(
                -6 * at / rate) * math.sin(2 * math.pi * beat[0] * at / rate))
    _write(path, samples, rate, 2)


def _write(path, samples, rate, channels):
    data = samples.tobytes()
    form = struct.pack('<HHIIHH', 1, channels, rate, rate * channels * 2, channels * 2, 16)
    body = b'WAVEfmt ' + struct.pack('<I', len(form)) + form
    body += b'data' + struct.pack('<I', len(data)) + data
    Path(path).write_bytes(b'RIFF' + struct.pack('<I', len(body)) + body)


def read(path):
    """(rate, channels), each channel an array of whole numbers."""
    path = Path(path)
    if path.stat().st_size > MOST_BYTES:
        raise NoSound('too long')
    raw = path.read_bytes()
    if len(raw) < 12 or raw[:4] != b'RIFF' or raw[8:12] != b'WAVE':
        raise NoSound('no WAV file')
    at, form = 12, None
    while at + 8 <= len(raw):
        name, size = raw[at:at + 4], int.from_bytes(raw[at + 4:at + 8], 'little')
        at += 8
        if name == b'fmt ':
            if size < 16 or at + size > len(raw):
                raise NoSound('its format is cut off')
            kind, channels, rate, _, frame, bits = struct.unpack_from('<HHIIHH', raw, at)
            if kind not in (1, 0xFFFE) or bits != 16 or not 1 <= channels <= 8 \
                    or frame != 2 * channels or not 8000 <= rate <= 192000:
                raise NoSound('a format that is not expected')
            form = rate, channels
        elif name == b'data':
            if form is None:
                raise NoSound('sound before its format')
            rate, channels = form
            # QEMU writes the size at its end only: 0 stands there if it was killed.
            end = min(at + size, len(raw)) if size else len(raw)
            samples = array.array('h')
            samples.frombytes(raw[at:at + (end - at) // (2 * channels) * 2 * channels])
            if sys.byteorder == 'big':
                samples.byteswap()
            return rate, [samples[channel::channels] for channel in range(channels)]
        at += size + size % 2
    raise NoSound('no sound in it')


def _window(samples, begin, count, hertz, rate):
    """The amplitude of `hertz` in a window, and the RMS of everything in it."""
    turn = 2 * math.pi * hertz / rate
    twice_cos = 2 * math.cos(turn)
    one = two = energy = 0.0
    for sample in samples[begin:begin + count]:
        one, two = sample + twice_cos * one - two, one
        energy += sample * sample
    power = one * one + two * two - twice_cos * one * two
    return 2 * math.sqrt(max(power, 0.0)) / count, math.sqrt(energy / count)


def ends(path, hertz):
    """How loud a tone is when it begins and when it ends, for one that changes meanwhile: the
    decibels of the first and last second of it in the first channel. Other sounds do not count.
    """
    rate, channels = read(path)
    parts = [level(channels[0][at:at + rate], rate, hertz)
             for at in range(0, len(channels[0]), rate)]
    whole = [part['db'] for part in parts if part and part['seconds'] > 0.8]
    return [whole[0], whole[-1]] if whole else None


def strikes(path, hertz, last=None):
    """How loud a struck note is as it hits and 0.3 seconds later, as it rings: two levels in
    decibels, in the middle of all its strikes in the first channel, or None without any. Only
    the `last` seconds count, if that is given: Windows plays a sound of its own at its start."""
    rate, channels = read(path)
    return _struck(channels[0][-int(last * rate) if last else 0:], rate, hertz)


def _struck(samples, rate, hertz):
    period = round(rate / hertz)
    hop = period // 4
    sizes = [_window(samples, at, period, hertz, rate)[0]
             for at in range(0, len(samples) - period, hop)]
    later, found = round(0.3 * rate / hop), []
    loud, at = max(sizes, default=0) / 2, 0
    if loud < 3:
        return None
    while at + later + 4 < len(sizes):
        if sizes[at] <= loud:
            at += 1
            continue
        peak = max(range(at, at + 12), key=lambda one: sizes[one])  # within three periods
        if peak + later < len(sizes):
            found.append((sizes[peak], sizes[peak + later]))
        at = peak + later
    if not found:
        return None
    return [round(decibels(sorted(each)[len(each) // 2]), 2) for each in zip(*found)]


def clicks(path):
    """Where a low tone in the first channel jumps, by the bend of its wave, in seconds: the jumps
    that stand alone, and the gaps. A gap is a piece that a busy host lost: the tone jumps where
    it begins and where it ends, within 20 ms. A click that is two jumps is taken for one, too.
    """
    rate, channels = read(path)
    jumps = [at for at, (one, two, three) in enumerate(
        zip(channels[0], channels[0][1:], channels[0][2:])) if abs(one - 2 * two + three) > 330]
    groups = []
    for at in jumps:
        if groups and at - groups[-1][-1] < rate // 50:
            groups[-1].append(at)
        else:
            groups.append([at])
    # One jump is a bend in two samples that follow each other.
    alone = [group for group in groups if group[-1] - group[0] < 5]
    return [[round(group[0] / rate, 3) for group in groups if (group in alone) == single]
            for single in (True, False)]


def course(path, hertz, every=1.0, struck=False):
    """The tone's level in the first channel for each `every` seconds of a recording of any
    length: decibels, or None where it does not play. For a struck note it is what `strikes`
    gives: the level in between depends on where the seconds begin."""
    found = []
    with open(path, 'rb') as file:
        head = file.read(4096)
        at = head.find(b'data')
        _, channels, rate, _, _, bits = struct.unpack_from('<HHIIHH', head, head.find(b'fmt ') + 8)
        if at < 0 or bits != 16 or not 1 <= channels <= 8:
            raise NoSound('a format that is not expected')
        file.seek(at + 8)
        while raw := file.read(round(every * rate) * 2 * channels):
            samples = array.array('h')
            samples.frombytes(raw[:len(raw) // (2 * channels) * 2 * channels])
            if struck:
                found.append(_struck(samples[::channels], rate, hertz))
                continue
            part = level(samples[::channels], rate, hertz)
            found.append(part and part['db'])
    return found


def decibels(amplitude):
    return max(SILENT, 20 * math.log10(amplitude / 32767)) if amplitude > 0 else SILENT


def level(samples, rate, hertz):
    """How loud the tone is where it plays, how much of the sound is something else, and for how
    long it plays: {'db', 'rest_db', 'seconds'}, or None if it does not play.

    A window belongs to the tone if more than half of its energy is the tone's. The level is the
    median of these windows, so that neither the begin nor a gap counts. `rest_db` is what is
    not the tone, against the tone: harmonics of something that limits, and noise.
    """
    # Whole periods, so that the tone does not leak out of its window.
    count = round(round(WINDOW_S * hertz) * rate / hertz)
    found = []
    for begin in range(0, len(samples) - count + 1, count):
        if max(samples[begin:begin + count:16], default=0) == 0:
            continue
        amplitude, rms = _window(samples, begin, count, hertz, rate)
        own = amplitude / math.sqrt(2)
        if amplitude > 3 and own * own > 0.5 * rms * rms:
            rest = math.sqrt(max(rms * rms - own * own, 0.0))
            found.append((amplitude, decibels(rest * math.sqrt(2)) - decibels(amplitude)))
    if not found:
        return None
    found.sort()
    middle = found[len(found) // 2]
    rests = sorted(rest for _, rest in found)
    return {'db': round(decibels(middle[0]), 2), 'rest_db': round(rests[len(rests) // 2], 1),
            'seconds': round(len(found) * count / rate, 1)}


def levels(path, tones):
    """{hertz: [level of each channel]}"""
    rate, channels = read(path)
    return {hertz: [level(samples, rate, hertz) for samples in channels] for hertz in tones}


def main(argv):
    if len(argv) < 2:
        sys.exit(__doc__.split('\n\n')[1].strip())
    for hertz, found in levels(argv[0], [int(text) for text in argv[1:]]).items():
        print(f'{hertz} Hz:', '; '.join(
            'not there' if one is None else
            f'{one["db"]} dB for {one["seconds"]} s, the rest {one["rest_db"]} dB'
            for one in found))


if __name__ == '__main__':
    main(sys.argv[1:])
