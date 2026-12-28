#!/usr/bin/env python3
"""Tries the measuring kit's prototype on simulated devices whose answer is known, and prints what
it says beside what is true (plan/adhoc/scratch-measuring-kit.md).

    run.py FOLDER [CASE...]     every case, or those named; the files stay in FOLDER

No sound is played or recorded: everything is files. Three cases run at a time.
"""
import concurrent.futures
import csv
import pathlib
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[3]
KIT, SIMULATE = (ROOT / 'build/probe' / name for name in ('kit', 'simulate'))

# What the device is, and how the evening goes wrong. The recording of a real one never begins
# with the signal, and its clock is its own.
USUAL = 'begin=2.3 ppm=50'
DEVICES = {
    'nothing': 'volume=-2',
    'filter': 'bass=0.8 input=-9',
    'filter_strong': 'bass=1 input=-12',
    'filter_treble': 'bass=0.6 treble=0.5 input=-9',
    'allpass': 'bass=0.8 input=-9 allpass=80',
    'follows': 'bass=0.8 input=-9 follow=0.2,-18,20,300',
    'follows_slowly': 'bass=0.8 input=-9 follow=0.1,-18,200,2000',
    'follows_1dB': 'bass=0.8 input=-9 follow=0.05,-18,20,300',
    'follows_0.3dB': 'bass=0.8 input=-9 follow=0.015,-18,20,300',
    'follows_0.1dB': 'bass=0.8 input=-9 follow=0.005,-18,20,300',
    'moving': 'bass=0.8 moving=0.5 input=-14',
    'overloads_late': 'bass=0.8 input=-9 clip=4',
    'clips': 'bass=0.8 input=-9 clip=-4',
    'bends_1%': 'bass=0.8 input=-9 bend=0.01',
    'bends_0.03%': 'bass=0.8 input=-9 bend=0.0003',
    'noise_hum': 'bass=0.8 input=-9 noise=-75 hum=-65',
    'at_44100': 'bass=0.8 input=-9 play=44100',
    'recorded_44100': 'bass=0.8 input=-9 record=44100',
    '16_bits': 'bass=0.8 input=-9 bits=16',
    'swapped': 'bass=0.8 input=-9 swap',
    'mono': 'bass=0.8 input=-9 mono',
    'late': 'bass=0.8 input=-9 late=5',
    'too_late': 'bass=0.8 input=-9 late=12',
    'short': 'bass=0.8 input=-9 end=38',
    'too_short': 'bass=0.8 input=-9 end=10',
    'too_loud': 'bass=0.8 card_clip=-3',
    'too_soft': 'bass=0.8 input=-70',
    'skips': 'bass=0.8 input=-9 skip=480',
}
# The same through a card that hisses, distorts and whose clock wanders, in both recordings.
POOR = 'card_noise=-80 card_bend=0.0005 wander=0.3'
DEVICES |= {'poor_' + name: '%s %s' % (DEVICES[name], POOR)
            for name in ('nothing', 'filter', 'follows_0.3dB', 'bends_0.03%')}
CARDS = {  # recordings without a device
    'card_follows': 'windows=follow',
    'card_gate': 'windows=gate',
    'card_equalizer': 'bass=0.6 input=-9',
    'card_overloaded': 'clip=-9',
}


def build(name):
    subprocess.run([ROOT / 'tools/probe.py', HERE / name, '--no-run', '--cxx', 'gcc'], check=True,
                   stdout=subprocess.DEVNULL)


def run(program, *words):
    """What the program printed, and whether it was content."""
    done = subprocess.run([str(program), *map(str, words)], text=True, stdout=subprocess.PIPE)
    if done.returncode < 0:
        raise SystemExit('%s was ended by signal %d' % (words, -done.returncode))
    return done.stdout, done.returncode == 0


def against(measured, truth):
    """How far the curve and its phase are from the truth."""
    with open(measured) as file:
        got = list(csv.DictReader(file))
    with open(truth) as file:
        true = [[float(each) for each in row] for row in csv.reader(file)]
    gain = max((abs(float(g['db']) - t[1]), t[0]) for g, t in zip(got, true) if t[0] < 19000)
    turn = max((abs((float(g['phase_degrees']) - t[2] + 180) % 360 - 180), t[0])
               for g, t in zip(got, true) if 22 < t[0] < 10000)
    return ('  truth: the curve is off by %.3f dB at most (%.0f Hz), its phase by %.1f degrees '
            '(%.0f Hz)\n' % (*gain, *turn))


def case(folder, name):
    what = CARDS.get(name) or DEVICES[name]
    test, cable = folder / 'test.wav', folder / 'cable.wav'
    if name.startswith('poor'):
        cable = folder / (name + '.cable.wav')
        run(SIMULATE, test, cable, 'begin=1.2', 'ppm=50', 'volume=-2', 'seed=2', *POOR.split())
    recording, truth, out =(folder / (name + end) for end in ('.wav', '.truth', ''))
    usual = [] if 'late' in what else USUAL.split()
    said = '\n== %s: %s\n' % (name, what)
    said += run(SIMULATE, test, recording, *usual, *what.split(), 'truth=%s' % truth)[0]
    if name in CARDS:
        said += run(KIT, 'read', test, recording)[0]
    else:
        text, good = run(KIT, 'read', test, cable, recording, out)
        said += text if name.startswith('poor') else text[text.index('With the device'):]
        if good and 'moving' not in what:
            said += against('%s.csv' % out, truth)
    recording.unlink()
    return said


def main():
    folder = pathlib.Path(sys.argv[1])
    folder.mkdir(parents=True, exist_ok=True)
    wanted = sys.argv[2:] or [*CARDS, *DEVICES]
    build('kit.cpp')
    build('simulate.cpp')
    test, cable = folder / 'test.wav', folder / 'cable.wav'
    print(run(KIT, 'signal', test)[0], end='')
    run(SIMULATE, test, cable, 'begin=1.2', 'ppm=50', 'volume=-2', 'seed=2')
    print(run(KIT, 'read', test, cable)[0], end='')
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        for said in pool.map(lambda name: case(folder, name), wanted):
            print(said, end='', flush=True)


if __name__ == '__main__':
    main()
