#!/usr/bin/env python3
"""Tries the measuring kit on simulated devices whose answer is known, and fails when it says
something else (plan/adhoc/scratch-measuring-kit.md).

    run.py FOLDER [CASE|CLASS...] [-v]     every case, or those named; -v prints what the kit said

The classes: cards, ours, poor (through a poor card), first, second and third (the trials by another
author), pairs (two units, what one does that the other does not). No sound is played or recorded:
everything is files. The recordings stay in FOLDER, and are made again only when the signal or a
simulator changed. Four cases run at a time.

A run that had to make many recordings ends there with exit 3, and the next one reads them, so that
each fits into ten minutes. Naming a class or a few cases is for the work on the kit.
"""
import collections
import concurrent.futures
import csv
import functools
import hashlib
import pathlib
import re
import subprocess
import sys
import threading

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[4]
KIT, SIMULATE, TRIAL = (ROOT / 'build/probe' / name for name in ('kit', 'simulate', 'trial'))
JOBS = 4
MANY = 30  # recordings made, after which a run does not read them too
SONG = 20  # seconds of it; an evening has 40, and the answers were the same with that

# What must be found, and behind "+" what may be, as it is true too or cannot be told apart.
PLAIN = 'plain'
OURS = {  # simulate.cpp's devices
    'nothing': ('volume=-2', PLAIN),
    'filter': ('bass=0.8 input=-9', PLAIN),
    'filter_strong': ('bass=1 input=-12', PLAIN),
    'filter_treble': ('bass=0.6 treble=0.5 input=-9', PLAIN),
    'turned': ('bass=0.8 input=-9 allpass=80', PLAIN),
    'follows': ('bass=0.8 input=-9 follow=0.2,-18,20,300', 'follows + overtones'),
    'follows_slowly': ('bass=0.8 input=-9 follow=0.1,-18,200,2000', 'follows'),
    'follows_1dB': ('bass=0.8 input=-9 follow=0.05,-18,20,300', 'follows + overtones'),
    'follows_0.3dB': ('bass=0.8 input=-9 follow=0.015,-18,20,300', 'follows'),
    'follows_0.1dB': ('bass=0.8 input=-9 follow=0.005,-18,20,300', 'follows'),
    'moving': ('bass=0.8 moving=0.5 input=-14', 'follows'),
    'overloads_late': ('bass=0.8 input=-9 clip=4', 'bends'),
    'clips': ('bass=0.8 input=-9 clip=-4', 'bends'),
    'bends_1%': ('bass=0.8 input=-9 bend=0.01', 'overtones'),
    'bends_0.03%': ('bass=0.8 input=-9 bend=0.0003', 'overtones'),
    'noise_hum': ('bass=0.8 input=-9 noise=-75 hum=-65', PLAIN),
    'at_44100': ('bass=0.8 input=-9 play=44100', PLAIN),
    'recorded_44100': ('bass=0.8 input=-9 record=44100', PLAIN),
    '16_bits': ('bass=0.8 input=-9 bits=16', PLAIN),
    'swapped': ('bass=0.8 input=-9 swap', PLAIN),
    'mono': ('bass=0.8 input=-9 mono', 'mixes'),
    'late': ('bass=0.8 input=-9 late=5', 'AGAIN began'),
    'too_late': ('bass=0.8 input=-9 late=12', 'AGAIN began'),
    'short': ('bass=0.8 input=-9 end=38', ''),
    'too_short': ('bass=0.8 input=-9 end=10', 'AGAIN ended'),
    'too_loud': ('bass=0.8 card_clip=-3', 'bends'),  # the input's end is not at full scale
    'cut_off': ('bass=0.8', 'AGAIN too loud'),
    'too_soft': ('bass=0.8 input=-70', 'AGAIN too soft'),
    'skips': ('bass=0.8 input=-9 skip=480', 'AGAIN missing'),
}
# The same through a card that hisses, distorts and whose clock wanders, in both recordings.
POOR = 'card_noise=-80 card_bend=0.0005 wander=0.3'
OURS |= {'poor_' + name: ('%s %s' % (OURS[name][0], POOR), OURS[name][1])
         for name in ('nothing', 'filter', 'follows_0.3dB', 'bends_1%')}
# Its 0.03 % are less than such a card has itself: that no one can tell.
OURS['poor_bends_0.03%'] = ('%s %s' % (OURS['bends_0.03%'][0], POOR), 'plain | overtones')
CARDS = {  # recordings without a device
    'card_follows': ('windows=follow', 'AGAIN with its level'),
    'card_gate': ('windows=gate', 'AGAIN silence is perfect'),
    'card_equalizer': ('bass=0.6 input=-9', 'AGAIN should be flat'),
    'card_overloaded': ('clip=-9', 'AGAIN overloaded'),
}
BLIND = {  # trial.cpp's devices, by another author; and the level at which the card hears them
    'ring': (-17, PLAIN), 'ring28': (-20, PLAIN), 'ring39': (-20, PLAIN), 'ring2': (-20, PLAIN),
    'phones': (-7, PLAIN), 'trial_allpass': (0, PLAIN),
    # A detector that is fast for the bass moves within a wave, and that is an overtone too.
    'corner': (-6, 'follows + overtones'), 'slowbass': (-8, 'follows + overtones'),
    'upward': (-6, 'follows + overtones'), 'hold': (-4.5, 'follows + overtones'),
    'limiter': (-2, 'follows + overtones'), 'sag': (-6, 'follows + bends overtones'),
    'overtones': (-6, 'overtones'), 'crossover': (-6, 'bends'),
    'cross_small': (-6.5, 'overtones | bends'), 'drift': (-6, 'drifts + overtones bends'),
    'breath': (-6, 'noise'), 'breath60': (-6.5, 'noise'),
    'widener': (0, 'mixes'), 'crosstalk': (-6.5, 'mixes'),
    'near_slow': (-4.5, 'follows + bends'),
    # Half a decibel more after a long silence, which only the beginning of the take has.
    'near_lift': (-5.5, 'drifts overtones | drifts bends'),
    'knee': (-6.5, 'bends'), 'slew': (-6.5, 'overtones'),
}
SECOND = {  # the same author's next trial, trial_second.hpp
    'ring45': ('auto', PLAIN), 'steep': (-39, PLAIN), 'hums': (-9, PLAIN),
    'notchy': ('auto', PLAIN),
    'jitter': (-9, 'noise'), 'capleak': (-9, 'mixes'), 'feedback': (-9, 'overtones | bends'),
    'slewing': (-9, 'overtones | bends'), 'slowlift': (-9, 'follows | drifts'),
    'ceramic': (-9, 'overtones | bends'), 'gate': (-9, 'follows + noise'),
    'heat': (-9, 'follows | drifts'), 'deesser': (-9, 'follows + overtones'),
    'bassducks': (-9, 'follows + overtones'), 'oneside': (-9, 'bends | overtones'),
    'grid': (-9, 'overtones | noise + overtones'), 'hunting': (-9, 'follows + overtones'),
    'ringfollow': ('auto', 'follows + overtones'),
    'a1': (-9, 'bends noise | overtones noise'), 'c2': (-9, 'follows + overtones bends'),
}
SECOND |= {name + '_poor': SECOND[name]
           for name in ('ring45', 'hums', 'notchy', 'slewing', 'capleak')}
SECOND['slewing_poor'] = (-9, 'overtones | bends | unexplained')
MISSING, SIDES = 'AGAIN channel is missing', 'THE TWO SIDES ARE NOT ALIKE'
TREBLE = 'LOUD TREBLE COMES OUT SOFTER'
THIRD = {'third_' + name: case for name, case in {  # and the last one, trial_third.hpp
    'ring': ('auto', PLAIN), 'steep': (-35, PLAIN), 'notchy': ('auto', PLAIN),
    'hums': (-9, PLAIN), 'hums_a': (-9, PLAIN), 'hums_b': (-9, PLAIN),
    'jitter': (-9, 'noise'), 'capleak': (-9, 'mixes'), 'feedback': (-9, 'overtones | bends'),
    'slewing': (-9, 'overtones', TREBLE), 'slewing_a': (-9, 'overtones | unexplained', TREBLE),
    'slewing_b': (-9, 'overtones | bends', TREBLE),
    'slowlift': (-9, 'follows | drifts', 'The bass may be fuller'),
    'ceramic': (-9, 'overtones | bends'), 'gate': (-9, 'follows + noise'),
    'heat': (-9, 'follows | drifts'), 'deesser': (-9, 'follows + overtones'),
    'bassducks': (-9, 'follows + overtones'), 'oneside': (-9, 'bends | overtones'),
    'grid': (-9, 'overtones | noise + overtones'), 'hunting': (-9, 'follows + overtones'),
    'ringfollow': ('auto', 'follows + overtones'),
    'nothing': (-2, PLAIN, 'IT CHANGES NOTHING'),
    'leftdead': (-9, MISSING), 'dead_a': (-9, MISSING), 'dead_b': (-9, MISSING),
    'under': (-9, 'unexplained', 'too small to hear'),
    'tremolo': (-9, 'wanders'), 'tremolo_a': (-9, 'wanders'), 'tremolo_b': (-9, 'wanders'),
    'echo': (-9, PLAIN),  # which "What this does not tell" names
    'lopsided': (-9, PLAIN, SIDES), 'lopsided_a': (-9, PLAIN, SIDES),
    'lopsided_b': (-9, PLAIN, SIDES), 'swapped': (-9, PLAIN, 'or in the unit itself'),
}.items()}
THIRD |= {name + '_poor': THIRD[name] for name in map('third_{}'.format, (
    'ring', 'steep', 'deesser', 'slowlift', 'tremolo'))}
TRIALS = SECOND | THIRD
# Two units with one cable: the words that must be there, and those that must not.
CURVES, SAME = 'Their curves are up to', 'finds nothing that one does'
PAIRS = {
    'a1+a2': (['a1 (adds|bends)', 'a1 has noise that comes'], ['a2 (adds|bends|has|turns)']),
    'b1+b2': ([CURVES, SAME], ['turns the sound', 'rings']),
    'c1+c2': (['c2 turns the sound up and down'], ['c1 (adds|bends|has|turns)']),
    'd1+d2': (['d2 .*slower'], [SAME, 'd1 .*slower']),
    'd1+d1_again': ([SAME], [CURVES]),
    'f1+f2': ([CURVES, 'In silence f1 has'], ['turns', 'adds', 'bends']),
    'a1_poor+a2_poor': (['a1_poor (adds|bends)'], ['a2_poor (adds|bends|has|turns)']),
    'd1_poor+d1_again_poor': ([SAME], [CURVES]),
    'third_e1+third_e2': (['e2 is slower than third_e1: when', 'e2 is slower than third_e1: after'],
                          [CURVES, 'e1 is slower']),
}
CLASSES = {'cards': CARDS, 'ours': [each for each in OURS if 'poor' not in each],
           'poor': [each for each in (*OURS, *TRIALS) if 'poor' in each],
           'first': BLIND, 'second': [each for each in SECOND if 'poor' not in each],
           'third': [each for each in THIRD if 'poor' not in each], 'pairs': PAIRS}


def build(path):
    fast = ['--flags=-O3 -march=x86-64-v3 -ffp-contract=off'] if path.stem == 'simulate' else []
    subprocess.run([ROOT / 'tools/probe.py', path, '--no-run', '--cxx', 'gcc', *fast], check=True,
                   stdout=subprocess.DEVNULL)


def run(program, *words):
    done = subprocess.run([str(program), *map(str, words)], text=True, stdout=subprocess.PIPE,
                          timeout=1200)
    if done.returncode < 0 or done.returncode > 1:
        raise SystemExit('%s: exit %d\n%s' % (words, done.returncode, done.stdout))
    return done.stdout


MAKING = collections.defaultdict(threading.Lock)  # two pairs may want one recording
MADE = []  # by this run


def recorded(folder, name, program, words):
    """The recording of that name, made when it is not there; and what was printed when it was."""
    out, said = folder / (name + '.wav'), folder / (name + '.made')
    key = '%s %s %s' % (' '.join(map(str, words)), digest(program), digest(folder / 'test.wav'))
    with MAKING[name]:
        if not (out.exists() and said.exists() and said.read_text().startswith(key + '\n')):
            said.unlink(missing_ok=True)
            text = run(program, folder / 'test.wav', out, *words)
            said.write_text(key + '\n' + text)
            MADE.append(name)
    return out, said.read_text().partition('\n')[2]


KNOWN = {}


def digest(path):
    if path not in KNOWN:
        with open(path, 'rb') as file:
            KNOWN[path] = hashlib.file_digest(file, 'sha256').hexdigest()
    return KNOWN[path]


def found_wrong(wanted, said, channel='FOUND'):
    """What is wrong with the answer, or nothing; of the left channel, or of the right one."""
    if wanted.startswith('AGAIN'):
        lines = [each for each in said.splitlines() if 'AGAIN' in each]
        return '' if any(wanted[6:] in each for each in lines) else 'must ask again: ' + wanted[6:]
    match = re.search(channel + r': ?(.*)', said)
    if not match:
        return 'no answer'
    got = set(match[1].split())
    must, _, may = wanted.partition('+')
    if not any(set(each.split()) <= got and got <= set(each.split()) | set(may.split())
               for each in must.split('|')):
        return '%s "%s", true is "%s"' % (channel, match[1], wanted)
    return ''


def against(measured, truth):
    """How far the curve and its phase are from the truth: dB, Hz, degrees, Hz."""
    with open(measured) as file:
        got = list(csv.DictReader(file))
    with open(truth) as file:
        true = [[float(each) for each in row] for row in csv.reader(file)]
    gain = max((abs(float(g['db']) - t[1]), t[0]) for g, t in zip(got, true) if t[0] < 19000)
    turn = max((abs((float(g['phase_degrees']) - t[2] + 180) % 360 - 180), t[0])
               for g, t in zip(got, true) if 22 < t[0] < 10000)
    return (*gain, *turn)


Later = re.compile('(%s)(_again)?(_poor)?' % '|'.join(  # a device of the later trials
    [*(each for each in TRIALS if 'poor' not in each), 'a2', 'b1', 'b2', 'c1', 'd1', 'd2', 'f1',
     'f2', 'third_e1', 'third_e2']))


def make(folder, name):
    """The recordings of a case, the cable's and the device's, and the simulator's words."""
    cable = folder / 'cable.wav'
    truth = folder / (name + '.truth')
    if later := Later.fullmatch(name):
        what, again, poor = later.groups()
        at = int(hashlib.sha256(name.encode()).hexdigest()[:4], 16)
        words = []
        if poor:
            words += ['noise=3.8', 'bend=2e-4', 'wander=0.3']
        if again:  # the same unit on another day
            words = [each for each in words if 'noise' not in each] + \
                ['gain=0.3', 'treble=-0.05', 'noise=4.25' if poor else 'noise=1.12']
        out, said = recorded(folder, name, TRIAL,
                             [what, 1 + at % 400 / 100, 0.1 + at % 60 / 100, at % 90 - 40, at,
                              TRIALS.get(what, (-9,))[0], *words])
        cable = folder / ('second_cable%s.wav' % (poor or ''))
    elif name in BLIND:
        at = list(BLIND).index(name)
        gain, wanted = BLIND[name]
        out, said = recorded(folder, name, TRIAL,
                             [name.removeprefix('trial_'), 1.1 + at * 0.73 % 4, 0.8 + at * 1.31 % 3,
                              -40 + at * 37 % 110, at, gain])
        cable = folder / 'trial_cable.wav'
    else:
        what, wanted = CARDS.get(name) or OURS[name]
        if name.startswith('poor'):
            cable, _ = recorded(folder, name + '.cable', SIMULATE,
                                ['begin=1.2', 'ppm=50', 'volume=-2', 'seed=2', *POOR.split()])
        usual = [] if 'late' in what else ['begin=2.3', 'ppm=50']
        out, said = recorded(folder, name, SIMULATE, [*usual, *what.split(), 'truth=%s' % truth])
    return cable, out, said


def judge(folder, name, said):
    """What the kit said, and what is wrong with it."""
    _, wanted, *words = CARDS.get(name) or OURS.get(name) or BLIND.get(name) or TRIALS[name]
    wrong = found_wrong(wanted, said) or found_wrong(wanted, said, 'right')
    for each in words:
        if not wrong and each not in said:
            wrong = 'does not say "%s"' % each
    if not wrong and SIDES in said and SIDES not in words:
        wrong = 'says "%s"' % SIDES
    if (name in OURS and 'moving' not in name and 'AGAIN' not in wanted and not wrong and
            (folder / (name + '.csv')).exists()):
        off = against(folder / (name + '.csv'), folder / (name + '.truth'))
        said += '  truth: the curve is off by %.3f dB (%.0f Hz), its phase by %.1f degrees ' \
                '(%.0f Hz)\n' % off
        # A follower has no one curve; the sweep has met it a little turned down.
        if off[0] > (0.8 if 'follows' in name else 0.2) or off[2] > 10:
            wrong = 'the curve is off'
    return said, wrong


def read_all(folder, cable, some):
    """The answers to some cases with one cable, by name."""
    pairs = [word for name, out, _ in some for word in (out, folder / name)]
    text = run(KIT, 'read', folder / 'test.wav', cable, *pairs)
    parts = dict(re.findall(r'^== (.*)\n((?:(?!== ).*\n)*)', text, re.M))
    return [(name, *judge(folder, name, said + parts[str(folder / name)]))
            for name, out, said in some]


def compare(folder, name):
    """The answer to two units with one cable."""
    pairs = []
    for each in name.split('+'):
        cable, out, _ = make(folder, each)
        pairs += [out, folder / each]
    said = run(KIT, 'read', folder / 'test.wav', cable, *pairs)
    between = '\n'.join(re.findall('^BETWEEN: (.*)', said, re.M))
    must, must_not = PAIRS[name]
    wrong = ['does not say "%s"' % each for each in must if not re.search(each, between)]
    wrong += ['says "%s"' % each for each in must_not if re.search(each, between)]
    return [(name, said, ', '.join(wrong) if between else 'no comparison')]


def groups(folder, wanted, pool):
    """Each a function without arguments that gives some answers; the kit reads a cable once for
    all in a group."""
    of_cable = {}
    yield from (functools.partial(compare, folder, name) for name in wanted if name in PAIRS)
    wanted = [each for each in wanted if each not in PAIRS]
    for name, (cable, out, said) in zip(wanted, pool.map(lambda each: make(folder, each), wanted)):
        if name in CARDS:
            yield lambda name=name, out=out, said=said: [
                (name, *judge(folder, name, said + run(KIT, 'read', folder / 'test.wav', out)))]
        else:
            of_cable.setdefault(cable, []).append((name, out, said))
    for cable, all_of_it in of_cable.items():
        many = max(1, -(-len(all_of_it) // JOBS))
        for i in range(0, len(all_of_it), many):
            yield functools.partial(read_all, folder, cable, all_of_it[i:i + many])


def main():
    words = [each for each in sys.argv[1:] if each != '-v']
    loud = '-v' in sys.argv
    folder = pathlib.Path(words[0])
    folder.mkdir(parents=True, exist_ok=True)
    wanted = [name for word in words[1:] or CLASSES for name in CLASSES.get(word, [word])]
    for name in ('kit.cpp', 'tests/simulate.cpp', 'tests/trial.cpp'):
        build(HERE.parent / name)
    run(KIT, 'signal', folder / 'test.wav', SONG)
    recorded(folder, 'cable', SIMULATE, ['begin=1.2', 'ppm=50', 'volume=-2', 'seed=2'])
    recorded(folder, 'trial_cable', TRIAL, ['cable', 1.7, 0.9, -18, 5, -2])
    recorded(folder, 'second_cable', TRIAL, ['cable', 2.4, 0.4, 21, 11, -2])
    recorded(folder, 'second_cable_poor', TRIAL, ['cable', 1.9, 0.3, -31, 12, -2, 'noise=3.8',
                                                  'bend=2e-4', 'wander=0.3'])
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(JOBS) as pool:
        single = dict.fromkeys(each for name in wanted for each in name.split('+'))
        list(pool.map(lambda each: make(folder, each), single))
        if len(MADE) > MANY:
            print('%d recordings made, NOTHING READ YET: run it once more' % len(MADE))
            return 3
        for some in pool.map(lambda each: each(), list(groups(folder, wanted, pool))):
            for name, said, wrong in some:
                print('[%s] %s%s' % ('FAIL' if wrong else 'ok', name,
                                     ': ' + wrong if wrong else ''))
                if loud or wrong:
                    print(said)
                failed += bool(wrong)
            sys.stdout.flush()
    print('%d cases, %d failed' % (len(wanted), failed))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
