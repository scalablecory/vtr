"""The steps 4 to 10 of decision 0254's first experiment, each start of the machine one job.

A finished part is in results.json, and is not done again: after a stop the same command goes
on. Every form of installation begins at the snapshot `base`, so none sees what another left.
What the guest wrote is data: names and sizes are checked, and nothing of it is run.
"""
import contextlib
import dataclasses
import json
from pathlib import Path
import re
import shutil
import time

import answer
import infs
import machine
import sound
import stick

HERE = Path(__file__).resolve().parent
SOFT, LOUD, BASS = 1000, 440, 60  # hertz; a tone is told from the others by its pitch
TONES = {'soft': (SOFT, -12.0), 'loud': (LOUD, 0.0), 'bass': (BASS, 0.0),
         'soft-bass': (BASS, -12.0), 'deep': (30, -12.0), 'high': (10000, -12.0)}
BEAT = 50  # hertz of beat.wav, a note that is struck each half second; not with 'bass' or 'deep'
NEAR = 0.5  # dB
# An output's identifier: in a device's name, and as a key of the registry.
OUTPUT = re.compile(r'(\{0\.0\.0\.00000000\}\.|\\Audio\\Render\\)(\{[0-9a-f-]{36}\})', re.I)
SCROLL = ('meta_l+up', *['tab'] * 5)  # the window as large as the screen, and on in its page
SETUP_S, START_S = 90 * 60, 15 * 60
# All that signtool's manifest names, or Windows does not start it.
KIT = ('signtool.exe', 'makecat.exe', 'mssign32.dll', 'wintrust.dll', 'wintrust.dll.ini',
       'appxsip.dll', 'appxpackaging.dll', 'opcservices.dll',
       'signtool.exe.manifest', 'makecat.exe.manifest',
       'Microsoft.Windows.Build.Signing.mssign32.dll.manifest',
       'Microsoft.Windows.Build.Signing.wintrust.dll.manifest',
       'Microsoft.Windows.Build.Appx.AppxSip.dll.manifest',
       'Microsoft.Windows.Build.Appx.AppxPackaging.dll.manifest',
       'Microsoft.Windows.Build.Appx.OpcServices.dll.manifest')
ALSO = ('cut_off.exe', 'plant.dll')  # programs of ours that try the installer


@dataclasses.dataclass(frozen=True)
class Files:
    """What goes into the machine and is not made here."""
    kit: Path  # the folder of the SDK's signtool.exe
    effects: Path  # with the DLLs of quieter, vendor and contour
    contour: Path  # contour.exe, with those of ALSO beside it

    def built(self):
        return [self.contour, *map(self.contour.with_name, ALSO)] + [
            self.effects / effect.dll for effect in (infs.QUIETER, infs.VENDOR, infs.CONTOUR)]

    def missing(self):
        need = [self.kit / name for name in KIT] + self.built()
        return [str(path) for path in need if not path.is_file()]

    def kept(self, folder):
        """The same with copies of what was built, so that a run of hours tries one build,
        whatever is built meanwhile."""
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir()
        for path in self.built():
            shutil.copyfile(path, folder / path.name)
        return Files(self.kit, folder, folder / self.contour.name)


def step(do, **values):
    return {'do': do, **values}


def play(*tones, level=1.0, **more):
    """`program`: the volume of the program that plays, beside the output's `level`."""
    return step('play', level=level, tones=[f'{name}.wav' for name in tones], **more)


def registry(text):
    """{(key, value's name): data} of what `reg export` wrote."""
    found, key = {}, ''
    for line in text.replace('\r\n', '\n').replace('\\\n', '').splitlines():
        if line.startswith('[') and line.endswith(']'):
            key = line[1:-1]
            found[key, ''] = ''
        elif '=' in line:
            name, _, data = line.partition('=')
            found[key, name] = data
    return found


def state(folder):
    """All that a removal must bring back, as one dictionary.

    Windows makes an output anew, with another identifier, when an extension comes to its card
    or goes. That is told by `outputs`; here each identifier is 'output 1' and so on.
    """
    found, names = {}, {}

    def named(match):
        return match[1] + names.setdefault(match[2].lower(), f'output {len(names) + 1}')
    for path in sorted(Path(folder).glob('state-*')):
        raw = path.read_bytes()
        text = raw.decode('utf-16' if raw[:2] == b'\xff\xfe' else 'utf-8', errors='replace')
        text = OUTPUT.sub(named, text)
        if path.suffix == '.reg':
            found |= {(path.name, *place): data for place, data in registry(text).items()}
        elif path.name != 'state-log.txt':
            found |= {(path.name, line): '' for line in text.splitlines()}
    return found


def outputs(folder):
    """The identifiers of the outputs that a start's list of devices has."""
    text = (Path(folder) / 'state-devices.txt').read_text(encoding='utf-8', errors='replace')
    return sorted({match[2].lower() for match in OUTPUT.finditer(text)})


def differences(before, after, noise=()):
    """{place: (before, after)} of what is new, gone or changed, without the places in `noise`."""
    return {place: (before.get(place), after.get(place))
            for place in sorted(set(before) | set(after))
            if place not in noise and before.get(place) != after.get(place)}


def verdict(drop):
    """Which of the two test effects a drop of the level shows."""
    for db, words in ((0, 'none'), (3, "the vendor's alone"), (6, 'ours alone'), (9, 'both')):
        if drop is not None and abs(drop - db) < NEAR:
            return words
    return 'not clear'


class Experiment:
    def __init__(self, vm, files, say=print):
        self.vm, self.files, self.say = vm, files, say
        self._path = vm.home / 'results.json'
        self.results = json.loads(self._path.read_text()) if self._path.exists() else {}
        self._beside = []  # files that a start takes along, for `ask`

    def part(self, name, do):
        """Does a part once, and keeps what it found."""
        if name not in self.results:
            began = time.monotonic()
            self.say(f'{name} ...')
            found = do()
            found['minutes'] = round((time.monotonic() - began) / 60, 1)
            self.results[name] = found
            part = self._path.with_suffix('.part')
            part.write_text(json.dumps(self.results, indent=1))
            part.replace(self._path)
            self.say(f'{name}: {json.dumps(found)}')
        return self.results[name]

    def forget(self, *parts):
        """So that the next run does them again. The results until now stay beside the new."""
        unknown = [part for part in parts if part not in self.results]
        if unknown:
            raise machine.Stopped(f'not done yet: {", ".join(unknown)}; there are: '
                                  + ', '.join(self.results))
        if parts:
            number = 1 + len(list(self._path.parent.glob('results-*.json')))
            shutil.copyfile(self._path, self._path.with_name(f'results-{number}.json'))
        for part in parts:
            del self.results[part]

    def ask(self, script, snapshot='base', beside=()):
        """Runs a PowerShell script of ours in the machine as it was at `snapshot`, or as the
        last start left it (None). It has what job.ps1 has: $out, $Stick, Run, Must and each
        step. Returns its words, and how much quieter than at `base` it played the soft tone.
        """
        if snapshot:
            self.vm.restore(snapshot)
        self._beside = [script, *beside]
        try:
            out = self.start(f'ask-{script.stem}', step('ask', script=script.name))
        finally:
            self._beside = []
        said = (out / 'answer.txt').read_text(encoding='utf-8-sig', errors='replace')
        return said, self._drop(out) if self.results.get('base') else None, out

    def _folder(self, steps, packages, setup):
        """All that the machine gets for one start."""
        folder = self.vm.home / 'files'
        shutil.rmtree(folder, ignore_errors=True)
        (folder / 'tones').mkdir(parents=True)
        (folder / 'kit').mkdir()
        shutil.copytree(HERE / 'guest', folder / 'guest')
        for tone, (hertz, db) in TONES.items():
            sound.tone(folder / f'tones/{tone}.wav', hertz, db, 3)
        sound.tone(folder / 'tones/beat.wav', BEAT, -6.0, 3, struck=True)
        sound.evening(folder / 'tones/evening.wav', TONES['soft'], (BEAT, -3.0))
        for tool in KIT:
            shutil.copyfile(self.files.kit / tool, folder / 'kit' / tool)
        for file in (self.files.contour, *map(self.files.contour.with_name, ALSO)):
            shutil.copyfile(file, folder / 'kit' / file.name)
        (folder / 'ask').mkdir()
        for file in self._beside:
            shutil.copyfile(file, folder / 'ask' / file.name)
        for effect, texts in packages.items():
            its = folder / 'packages' / effect.word.lower()
            its.mkdir(parents=True)
            for file, text in texts.items():
                (its / file).write_text(text, encoding='ascii', newline='\r\n')
            shutil.copyfile(self.files.effects / effect.dll, its / effect.dll)
        (folder / 'job.json').write_text(json.dumps({'steps': steps}))
        if setup:
            (folder / 'Autounattend.xml').write_text(answer.text(), encoding='utf-8')
        return folder

    def start(self, name, *steps, packages=None, iso=None, sound_as='card', keys=(), on=None,
              within=START_S, whole=True):
        """One start of the machine. Returns the folder of its results. `keys` are pressed after
        each picture. `on`: {words: what to do with the running machine when the guest says them
        (the step `say`)}. Not `whole`: the machine loses its power, and leaves no results.
        """
        stick.make(self.vm.stick, self._folder(steps, packages or {}, iso is not None))
        number = 1 + (len(list(self.vm.runs.iterdir())) if self.vm.runs.exists() else 0)
        run = self.vm.runs / f'{number:02}-{name}'
        with self.vm.started(run, iso=iso, sound_as=sound_as) as running:
            if iso:
                self._watch_setup(running)
            else:
                self._watch(running, within, keys, on or {})
        out = run / 'out'
        if not whole:
            return out
        stick.results(self.vm.stick, out)
        if not (out / 'done.txt').exists():
            why = out / 'error.txt'
            said = why.read_text(errors='replace').strip()[:600] if why.exists() else 'no word'
            raise machine.Stopped(f'the job {name} failed in {run}: {said}')
        return out

    @staticmethod
    def _watch_setup(running):
        # The disc asks for a key before it starts. Later nothing asks, and no key is sent.
        for _ in range(25):
            if running.on():
                running.key('spc')
                time.sleep(1)
        Experiment._watch(running, SETUP_S)

    @staticmethod
    def _watch(running, within, keys=(), on=()):
        """Waits for the end, with a picture each half minute for whoever looks for a reason."""
        began, taken, heard = time.monotonic(), set(), 0

        def look():
            nonlocal heard
            said = [line[5:].strip() for line in running.console().splitlines()
                    if line.startswith('vtr: ')]
            for words in said[heard:]:
                heard += 1
                if words in on:
                    on[words](running)
            half = int(time.monotonic() - began) // 30
            if half not in taken and running.on():
                taken.add(half)
                with contextlib.suppress(machine.Stopped, OSError):  # it may just be ending
                    running.picture(f'screen-{half:03}')
                    for key in keys:
                        running.key(key)
                        time.sleep(0.3)
        running.until_off(within, look)

    @staticmethod
    def levels(out, hertz):
        """The tone's level in each channel of a start's recording: decibels, or None."""
        return sound.levels(out.parent / 'sound.wav', [hertz])[hertz]

    def _soft(self, out):
        """The level of the tone that no limiter touches, or None if it is not there."""
        found = self.levels(out, SOFT)
        return found[0]['db'] if found[0] else None

    def _drop(self, out):
        level = self._soft(out)
        return None if level is None else round(self.results['base']['soft'] - level, 2)

    # --- The machine as Windows leaves it.
    def setup(self, iso):
        def do():
            self.vm.delete()  # a setup that did not come to its end cannot go on
            self.vm.make()
            self.start('setup', step('wait', seconds=60), iso=iso)
            self.vm.snapshot('fresh')
            return {}
        self.part('setup', do)

    def base(self):
        def do():
            self.vm.restore('fresh')
            # A new Windows is busy with itself at first.
            first = self.start('base', step('wait', seconds=180), step('card'),
                               play('soft', 'loud', 'soft-bass'), step('report'), step('state'))
            level = self._soft(first)
            if level is None:
                raise machine.Stopped(f'the output does not sound: {first.parent}')
            self.card(first)  # refused here and not after an hour, if it is not what we expect
            again = self.start('control', step('wait', seconds=60), step('state'))
            self.vm.snapshot('base')
            return {'out': str(first), 'control': str(again), 'soft': level,
                    'loud': self.levels(first, LOUD), 'soft bass': self.levels(first, BASS)}
        self.part('base', do)

    @staticmethod
    def card(out):
        cards = json.loads((out / 'card.json').read_text(encoding='utf-8-sig'))
        if len(cards) != 1:
            raise machine.Stopped(f'{len(cards)} sound cards')
        try:
            # The shortest that names the model.
            names = [name for name in cards[0]['hardware']
                     if re.search('&(DEV|PID)_', name) and '&REV_' not in name]
            return infs.Card(min(names, key=len), tuple(cards[0]['interfaces']))
        except ValueError as why:
            raise machine.Stopped(f'the sound card: {why}') from None

    def _packages(self, effect, form, outside=False, **how):
        card = self.card(Path(self.results['base']['out'])) if form == 'card' else None
        return {effect: infs.package(effect, form, card, outside, **how)}

    def _from_base(self, test_mode):
        self.vm.restore('base')
        if test_mode:
            self.vm.secure_boot(False)  # Windows refuses test mode while it is on
            self.start('test-mode', step('test_mode'))

    def _install(self, name, effect, form, **how):
        self.start(name, step('install', effect=effect.word.lower(), outside=False),
                   packages=self._packages(effect, form, **how))

    # --- Steps 5, 6, 7 and 9, for one form.
    def form(self, form):
        def alone():
            drops = {}
            for test_mode, words in ((False, 'as it is'), (True, 'in test mode')):
                self._from_base(test_mode)
                self._install(f'{form}-install', infs.QUIETER, form)
                out = self.start(f'{form}-play', play('soft', 'loud'), step('report'),
                                 step('state'))
                drops[words] = self._drop(out)
            heard = [verdict(drop) == 'ours alone' for drop in drops.values()]
            if not any(heard):
                # It may be there and wait to be chosen, which only the pictures show.
                out = self.start(f'{form}-settings', step('settings'), keys=SCROLL)
            return {'drops': drops, 'works': any(heard), 'test_mode': heard == [False, True],
                    'out': str(out)}

        def removed():
            self._from_base(found['test_mode'])
            self._install(f'{form}-again', infs.QUIETER, form)
            self.start(f'{form}-remove', step('remove', effect='quieter', id=infs.QUIETER.id),
                       step('forget_certificate'))
            out = self.start(f'{form}-removed', step('wait', seconds=60), play('soft'),
                             step('state'))
            base = self.results['base']
            before = state(base['out'])
            left = differences(before, state(out), differences(before, state(base['control'])))
            return {'drop': self._drop(out), 'left_count': len(left),
                    'same output': outputs(base['out']) == outputs(out),
                    'left': [' | '.join(place) for place in left][:80]}

        def beside():
            self._from_base(found['test_mode'])
            self._install(f'{form}-vendor', infs.VENDOR, 'card')
            vendor = self._drop(self.start(f'{form}-vendor-play', play('soft')))
            self._install(f'{form}-beside', infs.QUIETER, form)
            both = self._drop(self.start(f'{form}-beside-play', play('soft'), step('report')))
            return {'vendor': vendor, 'with ours': both, 'heard': verdict(both)}

        found = self.part(f'{form}: alone', alone)
        self.part(f'{form}: removed', removed)
        if found['works']:
            self.part(f'{form}: beside', beside)
        return found['works']

    # --- Step 8, with the form that works.
    def contour(self, form):
        self._from_base(self.results[f'{form}: alone']['test_mode'])
        self._install('contour-install', infs.CONTOUR, form)
        found = {}
        for level in (1.0, 0.5):  # with the bass and the room that Contour has at first
            out = self.start('contour-loud', play('bass', level=level))
            found[f'loud bass at volume {level}'] = self.levels(out, BASS)
            found[f'volume {level}'] = (out / 'volume.txt').read_text(errors='replace')[:200]
        knob = self.start('contour-knob', play('soft-bass', level=1.0), step(
            'as_user', commands=['status', 'treble 0', 'bass 1', 'status']))
        after = self.start('contour-bass', play('soft-bass'))  # as it was turned, and a restart
        # The knob moves while the tone plays.
        live = self.start('contour-live', step(
            'turn', tone='soft.wav', commands=['treble 0', 'bass 0']))
        found |= {'said': (knob / 'as-user.txt').read_text(errors='replace')[:1500],
                  'soft bass at first': self.levels(knob, BASS),
                  'soft bass when turned': self.levels(after, BASS),
                  'turned while it plays': sound.ends(live.parent / 'sound.wav', SOFT)}
        if form != 'card':  # to Windows this card is another one, which needs its own INF
            out = self.start('contour-by-windows', step('wait', seconds=60),
                             play('bass', level=0.5), sound_as='card without volume')
            found['loud bass at volume 0.5, by Windows'] = self.levels(out, BASS)
        return found

    # --- Another card: on USB, as headsets are, and then with 8 channels.
    def usb(self):
        """What each form does there. QEMU records two channels at most, so of the card with 8
        only this is told: whether the effect is in the engine's process while it plays.
        """
        self._from_base(False)
        plain = self.start('usb-plain', step('wait', seconds=60), step('card'), play('soft'),
                           sound_as='usb')
        found = {'plain': self._drop(plain)}
        for form in infs.FORMS:
            self._from_base(False)
            card = self.card(plain) if form == 'card' else None
            # The card has to be there when its extension comes.
            self.start(f'usb-{form}-install', step('wait', seconds=30),
                       step('install', effect='quieter', outside=False), sound_as='usb',
                       packages={infs.QUIETER: infs.package(infs.QUIETER, form, card)})
            out = self.start(f'usb-{form}-play', step('wait', seconds=30), play('soft'),
                             step('report'), sound_as='usb')
            found[form] = self._drop(out)
        # The card's form is still installed.
        out = self.start('usb-8-play', step('wait', seconds=60), play('soft'), step('report'),
                         sound_as='usb with 8 channels')
        said = (out / 'volume.txt').read_text(errors='replace')
        engine = (out / 'modules.txt').read_text(errors='replace').partition('audiodg.exe')[2]
        found['8 channels'] = {'channels': int(re.search(r'channels (\d+)', said)[1]),
                               'in the engine': 'quieter_effect.dll' in engine.split('\n')[0]}
        return found

    # --- Step 10: a DLL without any signature, and the engine's process unprotected.
    def unsigned(self, form):
        found = {}
        for name, more in (('protected', ()), ('unprotected', (step('unprotected'),))):
            self._from_base(False)
            self.start(f'unsigned-{name}', *more, step('install', effect='quieter', outside=True),
                       packages=self._packages(infs.QUIETER, form, outside=True))
            out = self.start(f'unsigned-{name}-play', play('soft'), step('report'))
            found[name] = self._drop(out)
        return found

    def run(self, iso):
        self.setup(iso)
        self.base()
        works = [form for form in infs.FORMS if self.form(form)]
        if works:
            self.part('contour', lambda: self.contour(works[0]))
        self.part('usb', self.usb)
        # Without one that works, the form that Microsoft documents.
        self.part('unsigned', lambda: self.unsigned(works[0] if works else 'card'))
        return report(self.results)


def report(results):
    """What was found, in lines for a person."""
    lines = []
    for form in infs.FORMS:
        alone = results.get(f'{form}: alone')
        if not alone:
            lines.append(f'{form}: not run')
            continue
        drops = ', '.join(f'{name} {drop} dB down' for name, drop in alone['drops'].items())
        lines.append(f'{form}: {"WORKS" if alone["works"] else "not heard"} ({drops})')
        if not alone['works']:
            lines.append('  perhaps it is only not chosen: see the settings in the pictures of '
                         + str(Path(alone['out']).parent))
        removed, beside = results.get(f'{form}: removed'), results.get(f'{form}: beside')
        if removed:
            lines.append(f'  after its removal {removed["drop"]} dB down, and '
                         f'{removed["left_count"]} places differ from before')
        if beside:
            lines.append(f"  beside a vendor's effect: {beside['heard']} "
                         f'({beside["vendor"]} dB before, {beside["with ours"]} dB with ours)')
    for name in ('contour', 'usb', 'unsigned'):
        lines.append(f'{name}: ' + (json.dumps(results[name]) if name in results else 'not run'))
    lines.append('spatial sound: not run (a person switches it on in the settings)')
    return re.sub(r'[^\x20-\x7e\n]', '?', '\n'.join(lines))
