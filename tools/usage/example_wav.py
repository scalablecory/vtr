"""Sound files for an example that a reader starts with a recording of their own: a driver of
`vtr_example(... DRIVER x.py)`, whose arguments are the example's command, makes one from a
formula, runs the example on it, and measures what it wrote with code that is not the library's.

    with example_wav.folder():                      # an empty directory, gone afterwards
        example_wav.write('talk.wav', 16000, 3, lambda t: (0.2 * tone(t, 440),))
        example_wav.show('./filter_hum talk.wav clean.wav 50')
        print(example_wav.level('clean.wav', 440))  # in dB, of the first channel

In a line for `show`, `./NAME` is the example. `folder` and `show` serve any other file too.

Users: libraries/media/{audio-dynamics,audio-meter,signal-envelope,signal-filter,signal-resample,
wav}, libraries/core/core and libraries/formats/json, each in examples/."""
import array
import contextlib
import math
import os
import shlex
import subprocess
import sys
import tempfile
import wave

COMMAND = [os.path.abspath(word) if os.path.exists(word) else word for word in sys.argv[1:]]


@contextlib.contextmanager
def folder():
    """Works in an empty directory, which is removed at the end."""
    before = os.getcwd()
    with tempfile.TemporaryDirectory() as directory:
        os.chdir(directory)
        try:
            yield
        finally:
            os.chdir(before)


def tone(t, hz):
    """A sine of the size 1 at the time t, in seconds."""
    return math.sin(2 * math.pi * hz * t)


def write(name, rate, seconds, sound):
    """Writes a file of 16 bits: `sound(t)` gives a sample for each channel, from -1 to 1."""
    samples = array.array('h')
    for n in range(round(rate * seconds)):
        samples.extend(round(32767 * max(-1.0, min(1.0, x))) for x in sound(n / rate))
    if sys.byteorder == 'big':
        samples.byteswap()
    with wave.open(name, 'wb') as f:
        f.setnchannels(len(sound(0)))
        f.setsampwidth(2)
        f.setframerate(rate)
        f.writeframes(samples.tobytes())


def read(name):
    """(rate, the first channel's samples) of a file of 16 bits."""
    with wave.open(name, 'rb') as f:
        if f.getsampwidth() != 2:
            sys.exit('%s has %d bytes a sample, not 2' % (name, f.getsampwidth()))
        samples = array.array('h', f.readframes(f.getnframes()))
        if sys.byteorder == 'big':
            samples.byteswap()
        return f.getframerate(), [x / 32768 for x in samples[::f.getnchannels()]]


def level(name, hz):
    """How loud the pitch is in the first channel, in dB: 0 for a sine that touches full scale.
    The first half second, in which a filter settles, is left out."""
    rate, samples = read(name)
    start = rate // 2
    # A Hann window: a loud tone must not hide a soft one beside it.
    count = len(samples) - start
    a = b = 0.0
    for n in range(count):
        x = samples[start + n] * (1 - math.cos(2 * math.pi * n / count))
        a += x * math.sin(2 * math.pi * hz * n / rate)
        b += x * math.cos(2 * math.pi * hz * n / rate)
    return 20 * math.log10(2 * math.hypot(a, b) / count + 1e-9)


def show_refused(line, kept):
    """Shows a command line that has to fail and to leave the file `kept` as it was."""
    with open(kept, 'rb') as f:
        before = f.read()
    if show(line) == 0:
        sys.exit('it did not refuse: ' + line)
    with open(kept, 'rb') as f:
        if f.read() != before:
            sys.exit('it changed %s: %s' % (kept, line))


def show(line):
    """Shows a command line, runs it, shows what it says, and returns its exit status."""
    print('$', line, flush=True)
    if COMMAND:
        name = os.path.basename(COMMAND[0]).removesuffix('.exe')
        line = line.replace('./' + name, shlex.join(COMMAND))
    p = subprocess.run(['sh', '-c', line], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, timeout=30)
    print(p.stdout.decode('utf-8', 'replace').replace('\r\n', '\n'), end='', flush=True)
    return p.returncode
