"""What the program that installs Contour has to know of Windows, and whether it does it: parts of
the experiment (experiment.py) after its first ten steps.

`wrong` in a part's result lists what is not as it should be, in sentences.
"""
import json
from pathlib import Path
import re
import time

import experiment
import infs
import sound

step, play = experiment.step, experiment.play
BASS, SOFT, BEAT = experiment.BASS, experiment.SOFT, experiment.BEAT
YES, NO = 'alt+y', 'esc'  # to Windows' question for an administrator's permission
STEPS = ('journal', 'program', 'listed', 'signing', 'trust', 'effect', 'card', 'cleaned',
         'volume', 'heard')  # install_step in vtr/audio_effect/installation.hpp
# Those at which a removal is told to be: the others have no part in it.
STEPS_BACK = ('trust', 'signing', 'volume', 'card', 'effect', 'program', 'listed', 'journal')


def beside(its, named):
    """A vendor's effect that its driver names in some way, and then ours in the list: how much
    quieter the tone is with the first and with both, after a restart each.
    """
    word, drops, out = named.replace(' ', '-'), [], None
    its._from_base(False)
    for effect, how in ((infs.VENDOR, {'named': named}), (infs.QUIETER, {})):
        name = f'{word}-{effect.word.lower()}'
        its._install(name, effect, 'card', **how)
        out = its.start(f'{name}-play', play('soft'), step('report'), step('state'))
        drops.append(its._drop(out))
    vendor, both = drops
    return {'vendor': vendor, 'with ours': both, 'out': str(out),
            'both heard': None not in drops and vendor > 1 and abs(both - vendor - 6) < 0.5}


def loud(its):
    """What Windows' limiter makes of a loud bass without any effect, to compare Contour with."""
    its._from_base(False)
    return {f'loud bass at volume {level}': its.levels(
        its.start('plain-loud', play('bass', level=level)), BASS)
        for level in (1.0, 0.5)}


# --- contour.exe itself.
def answers(out):
    """[(words, status, text)] of what a start's `contour` and `cut_off` steps said."""
    path = out / 'contour.txt'
    text = path.read_text(encoding='utf-8-sig', errors='replace') if path.exists() else ''
    return [(words, int(status), said) for words, status, said in
            re.findall(r'^> (.*)\n= (-?\d+)\n((?:(?!> ).*\n)*)', text.replace('\r\n', '\n'), re.M)]


def remains(out):
    """What was there of Contour, each time that the start was asked."""
    lines = (out / 'remains.txt').read_text(encoding='utf-8-sig').splitlines()
    return [json.loads(line) for line in lines if line.strip()]


def left(found):
    """What a removal should have taken, in sentences."""
    wrong = [f'certificate in {store}' for store, count in found['certificates'].items() if count]
    # Its own file, while it runs, is under another name until the next start.
    folders = [name for name in found['folders'] if not name.startswith('Contour-removed-')]
    return wrong + [f'{name}: {what}' for name, what in (
        ('keys', found['keys']), ('packages', found['packages']), ('folders', folders),
        ('journal', found['journal']), ('key', found['key']), ('listed', found['listed']),
        ('components', found['components']), ('cards', found['cards']),
        ('settings', found['settings'])) if what]


def is_whole(found):
    """What is wrong with an installation that has come to its end."""
    wrong = [f'certificate in {store}' for store, count in found['certificates'].items() if count]
    wrong += [f'{name} is missing' for name in ('listed', 'components', 'cards')
              if not found[name]]
    if not found['journal'].startswith('whole '):
        wrong.append(f'journal: {found["journal"]}')
    if found['files'] != ['Contour.exe'] and found['files'] != 'Contour.exe':
        wrong.append(f'files: {found["files"]}')
    if found['keys'] or found['packages'] != 2:
        wrong.append(f'keys {found["keys"]}, packages {found["packages"]}')
    return wrong


def refused(out, *status):
    """Commands of a start that did not end as they should: all with 0, or as `status` has it."""
    got = answers(out)
    want = status or (0,) * len(got)
    if len(got) != len(want):
        return [f'{len(got)} answers, not {len(want)}']
    return [f'{words}: {had}: {said.strip()}' for (words, had, said), wanted in zip(got, want)
            if had != wanted]


def bass(its, out):
    found = its.levels(out, BASS)[0]
    return found and found['db']


def is_heard(down):
    """Whether Contour runs, as it is at first: to make room for the bass, it turns all but the
    bass 8.6 dB down. `down` is how far the soft tone went down, or None without one."""
    return down is not None and 8 < down < 9.2


def contour(*commands):
    return step('contour', commands=list(commands))


INSTALL, REMOVE, STATUS = 'install --yes', 'remove --yes', 'status'
REMAINS = step('remains')
HELP = Path(__file__).resolve().parents[2] / 'examples/contour-windows/contour_help.out'
# How many decibels softer than without Contour each pitch is, by `bass` and `treble`: what
# libraries/media/contour computes for its enhancer behind the room that it needs. The first
# three are yellow, orange and red, which are fitted to the measured unit.
CURVES = {
    (0.6, 0): {30: 0.1, 60: 0.4, 1000: 8.6, 10000: 8.9},
    (0.8, 0): {30: 0.0, 60: 1.3, 1000: 12.0, 10000: 12.4},
    (1, 0): {30: 0.2, 60: 2.8, 1000: 14.9, 10000: 15.3},
    (1, 1): {30: 0.2, 60: 2.8, 1000: 14.7, 10000: 6.7},
    (0, 0): {30: 0.0, 60: 0.0, 1000: 0.0, 10000: 0.0}}


# The same for beat.wav with bass 0.8, by what is typed behind `contour movement`: what `status`
# says then, and how many decibels softer than without Contour a note is as it hits, 0.3 seconds
# later as it rings, and the voices. Computed with the effect itself, which has no other sound in
# Windows than on the computer that computed it.
MOVED = {
    'still': ('movement 0 (still)', 0.75, 1.21, 12.0),
    '0.1': ('movement 0.1 (deeper as it rings)', 1.84, 1.58, 13.1),
    '-0.5': ('movement -0.5 (deeper as it hits)', 4.02, 6.22, 17.0),
    'hits': ('movement -1 (deeper as it hits)', 5.29, 8.73, 19.5),
    'rings': ('movement 1 (deeper as it rings)', 5.89, 4.18, 18.5)}


# How much softer the voice of evening.wav is with bass 0.8 at a loud level: as it begins, when the
# beats have had their room, and after the pause. Computed as those of MOVED.
LOUD = (3.0, 8.7, 3.0)


def whole(its):
    """Installed, heard after a restart, and removed: what the comparison with the machine before
    leaves."""
    its.vm.restore('base')
    name = 'contour-exe'
    first = its.start(name, play('soft', level=0.5), contour(INSTALL, STATUS, 'help'), REMAINS)
    wrong = refused(first) + is_whole(remains(first)[0])
    if answers(first)[-1][2].strip() != HELP.read_text(encoding='utf-8').strip():
        wrong.append('the help is not contour_help.out')
    heard = its.start(f'{name}-play', play('soft', 'soft-bass'), contour(STATUS), step('report'))
    loudest = its.start(f'{name}-loud', play('bass', level=1.0))
    half = its.start(f'{name}-half', play('bass', level=0.5))
    gone = its.start(f'{name}-remove', contour('bass 0.8'), REMAINS, contour(REMOVE, STATUS),
                     REMAINS)
    turned, bare = remains(gone)
    wrong += refused(gone) + left(bare)
    if not turned['settings']:
        wrong.append('no setting is stored where it is looked for')
    after = its.start(f'{name}-removed', step('wait', seconds=60), REMAINS,
                      play('soft', 'soft-bass'), step('state'))
    wrong += left(remains(after)[0]) + remains(after)[0]['folders']
    base = its.results['base']
    before = experiment.state(base['out'])
    noise = experiment.differences(before, experiment.state(base['control']))
    places = experiment.differences(before, experiment.state(after), noise)
    plain = base['soft bass'][0]['db']
    lost, down = plain - bass(its, heard), its._drop(heard)
    if not is_heard(down) or lost > 1:
        wrong.append(f'the bass is {lost:.2f} dB down, and the rest {down} dB')
    if abs(bass(its, after) - plain) > 0.2:
        wrong.append('the bass is not as it was after the removal')
    return {'wrong': wrong, 'bass down': round(lost, 2), 'soft down': down,
            'loud bass at volume 1.0': its.levels(loudest, BASS),
            'loud bass at volume 0.5': its.levels(half, BASS),
            'after its removal, soft down': its._drop(after),
            'volumes': [remains(one)[-1]['volume'] for one in (first, gone, after)],
            'left_count': len(places), 'left': [' | '.join(place) for place in places][:80],
            'said': answers(first) + answers(gone)}


def curves(its):
    """The deep, the middle and the high, with the knobs turned as in CURVES."""
    its.vm.restore('base')
    every = play('deep', 'soft-bass', 'soft', 'high')
    out = its.start('curves-plain', every, contour(INSTALL), REMAINS)
    wrong, found = refused(out) + is_whole(remains(out)[0]), {}

    def heard(where):
        levels = {hertz: its.levels(where, hertz)[0] for hertz in CURVES[1, 0]}
        return {hertz: one and one['db'] for hertz, one in levels.items()}
    plain = heard(out)
    for (bass_at, treble_at), want in CURVES.items():
        name = f'bass {bass_at}, treble {treble_at}'
        out = its.start(f'curves-{bass_at}-{treble_at}', contour(
            f'bass {bass_at}', f'treble {treble_at}', STATUS), every)
        wrong += refused(out)
        if name not in answers(out)[-1][2]:
            wrong.append(f'{name}: status says {answers(out)[-1][2]}')
        found[name] = {hertz: None if None in (level, plain[hertz]) else
                       round(plain[hertz] - level, 2) for hertz, level in heard(out).items()}
        wrong += [f'{name}: {hertz} Hz is {down} dB down, not {want[hertz]}'
                  for hertz, down in found[name].items()
                  if down is None or abs(down - want[hertz]) > 0.3]
    return {'wrong': wrong, **found}


def movement(its):
    """The knob that lets the bass move with each blow: every place of it against MOVED, over a
    restart of the machine and of Windows' sound, turned while a tone plays, for a program that is
    turned down low, and gone with the removal."""
    its.vm.restore('base')
    both = play('beat', 'soft')

    def heard(where, plain=((0, 0), 0)):
        """How much softer the blow, what rings after it, and the voices are than `plain`."""
        notes, voices = sound.strikes(where.parent / 'sound.wav', BEAT), its.levels(where, SOFT)[0]
        if notes is None or voices is None:
            return None
        return ([round(was - now, 2) for was, now in zip(plain[0], notes)],
                round(plain[1] - voices['db'], 2))

    def quiet(name, *before):
        """A program at 1 % of its own volume, 40 dB down."""
        out = its.start(f'moved-quiet-{name}', *before, play('beat', program=0.01))
        return sound.strikes(out.parent / 'sound.wav', BEAT, last=2.9)

    def turned(name, *commands):
        """Where a tone clicks meanwhile, and where the host lost a piece of it."""
        out = its.start(f'moved-{name}', step('while_it_plays', tone='soft-bass.wav',
                                              commands=commands))
        wrong.extend(refused(out))
        return sound.clicks(out.parent / 'sound.wav')
    wrong, low = [], {'plain': quiet('plain')}
    before = turned('unturned', *['help'] * 7)
    out = its.start('moved-plain', both, contour(INSTALL), REMAINS)
    wrong, found = wrong + refused(out) + is_whole(remains(out)[0]), {}
    plain = heard(out)
    if plain is None:
        return {'wrong': [*wrong, 'the beat is not heard']}
    plain = [-one for one in plain[0]], -plain[1]

    def look(name, words, where):
        """Against what MOVED has for these words."""
        said, *want = MOVED[words]
        found[name] = heard(where, plain)
        if said not in answers(where)[-1][2]:
            wrong.append(f'{name}: status says {answers(where)[-1][2]}')
        if found[name] is None or max(abs(one - other) for one, other in zip(
                (*found[name][0], found[name][1]), want)) > 0.4:
            wrong.append(f'{name}: {found[name]} dB down, not {want}')
    for words in MOVED:
        out = its.start(f'moved-{words.replace(" ", "-")}', contour(
            'bass 0.8', f'movement {words}', STATUS), both)
        wrong += refused(out)
        look(words, words, out)
    look('after a restart', words, its.start('moved-again', contour(STATUS), both))
    look('after a restart of Windows\' sound', words, its.start(
        'moved-service', step('service'), contour(STATUS), both))
    low |= {how: quiet(how, contour(f'movement {how}')) for how in ('still', 'rings', 'hits')}
    after = turned('turned', *(f'movement {how}' for how in (
        'still', 'hits', 'rings', '0.1', 'rings', 'still', 'hits')))
    if len(after[0]) > len(before[0]):
        wrong.append(f'clicks while the knob was turned: {after[0]}, and without: {before[0]}')
    out = its.start('moved-remove', contour(REMOVE), REMAINS)
    return {'wrong': wrong + refused(out) + left(remains(out)[0]), **found,
            'a program turned down low': low,
            'clicks and gaps': {'without Contour': before, 'while it was turned': after}}


def loudness(its):
    """The loud level: a voice before loud beats, when they have had their room, and after a pause,
    against LOUD; and while other knobs are turned, and the level itself. How Windows' limiter
    takes the first beats is in the recording."""
    its.vm.restore('base')
    wrong = refused(its.start('level-install', contour(INSTALL)))

    def heard(name, *before):
        """The voice each half second, as decibels under the one that was played."""
        out = its.start(f'level-{name}', *before, play('evening'))
        wrong.extend(refused(out))
        return out, [db and round(experiment.TONES['soft'][1] - db, 1) for db in sound.course(
            out.parent / 'sound.wav', SOFT, every=0.5)]
    out, course = heard('loud', contour('bass 0.8', 'level loud', STATUS))
    if 'level loud: ' not in answers(out)[-1][2]:
        wrong.append(f'status says {answers(out)[-1][2]}')
    found = parts_of(course)
    if found is None or max(abs(one - want) for one, want in zip(found, LOUD)) > 0.4:
        wrong.append(f'the voice is {found} dB down, not {LOUD}')
    out = its.start('level-turned', step('while_it_plays', tone='soft.wav', commands=[
        'bass 1', 'movement hits', 'bass 0.3', 'movement still', 'bass 0.6', 'level steady',
        'level loud']))
    turned = levels_of(sound.course(out.parent / 'sound.wav', SOFT))
    wrong += refused(out)
    if turned != [-15, -21, -15]:
        wrong.append(f'heard while it was turned: {turned}')
    out = its.start('level-remove', contour(REMOVE), REMAINS)
    return {'wrong': wrong + refused(out) + left(remains(out)[0]), 'the voice': found,
            'each half second': course, 'while it was turned': turned}


def parts_of(course):
    """Of a course with a pause in it: the level as it begins, before the pause and behind it, each
    a second away from an edge, or None if these are not there. What Windows plays before it is
    another part."""
    parts = [[]]
    for db in course:
        if db is not None:
            parts[-1].append(db)
        elif parts[-1]:
            parts.append([])
    *_, song, again = [[], [], *(part for part in parts if len(part) > 5)]
    return (song[2], song[-3], again[2]) if song else None


def cut_off(its):
    """Killed at each step, and removed from there; the same on the way back; and installed over
    one that was killed."""
    its.vm.restore('base')
    wrong, steps = [], [play('soft', level=0.3)]
    for number in range(len(STEPS)):
        steps += [step('cut_off', words=f'install {number}'), contour(REMOVE), REMAINS]
    out = its.start('cut-install', *steps, within=30 * 60)
    wrong += refused(out, *(9, 0) * len(STEPS))
    volumes = [found['volume'] for found in remains(out)]
    for name, found in zip(STEPS, remains(out)):
        wrong += [f'killed at {name}: {one}' for one in left(found)]
    steps = [play('soft', level=0.3)]
    for name in STEPS_BACK:
        steps += [contour(INSTALL), step('cut_off', words=f'remove {STEPS.index(name)}'),
                  contour(REMOVE), REMAINS]
    out = its.start('cut-remove', *steps, within=30 * 60)
    wrong += refused(out, *(0, 9, 0) * len(STEPS_BACK))
    volumes += [found['volume'] for found in remains(out)]
    for name, found in zip(STEPS_BACK, remains(out)):
        wrong += [f'removal killed at {name}: {one}' for one in left(found)]
    out = its.start('cut-again', step('cut_off', words=f'install {STEPS.index("card")}'),
                    contour(INSTALL, INSTALL), REMAINS, contour(REMOVE), REMAINS)
    wrong += refused(out, 9, 0, 1, 0)
    wrong += is_whole(remains(out)[0]) + left(remains(out)[1])
    volumes += [found['volume'] for found in remains(out)]
    if len(set(volumes)) != 1:
        wrong.append('the volume changed')
    return {'wrong': wrong, 'volumes': sorted(set(volumes))}


def power(its):
    """The power goes at the steps where most is open: what is there at the next start, and that
    a removal then takes it."""
    wrong, found = [], {}
    for name in ('effect', 'card', 'volume'):
        its.vm.restore('base')
        its.start(f'power-{name}', step('cut_off', words=f'install {STEPS.index(name)} power'),
                  on={'cut the power': lambda running: running.unplug()}, whole=False)
        out = its.start(f'power-{name}-after', step('wait', seconds=30), REMAINS,
                        contour(REMOVE), REMAINS, play('soft'))
        there, after = remains(out)
        wrong += [f'{name}: {one}' for one in refused(out) + left(after)]
        if its._drop(out) is None:
            wrong.append(f'{name}: no sound')
        found[name] = left(there)
    return {'wrong': wrong, 'there after the start': found}


def card_again(its):
    """The card begins anew in each way that there is, and Contour goes on without anybody."""
    its.vm.restore('base')
    out = its.start('again-install', contour(INSTALL))
    wrong, found = refused(out), {}
    for how in ('restart', 'found', 'driver'):
        out = its.start(f'again-{how}', step('card_again', how=how), REMAINS,
                        play('soft', 'soft-bass'), contour(STATUS), step('report'))
        found[how] = {'soft down': its._drop(out), 'volume': remains(out)[0]['volume']}
        wrong += [f'{how}: {one}' for one in refused(out) + is_whole(remains(out)[0])]
        if not is_heard(found[how]['soft down']):
            wrong.append(f'{how}: not heard')
    out = its.start('again-remove', contour(REMOVE), REMAINS)
    return {'wrong': wrong + refused(out) + left(remains(out)[0]), **found}


def unplugged(its):
    """A card on USB is taken out and put in again while the machine runs, as an output goes with
    its screen; and Contour is removed while the card is away. What a listener had set may stay
    then: it is told, with what the next installation makes of it."""
    its.vm.restore('base')
    on = {'take the card out': lambda running: running.take_card_out(),
          'put the card in': lambda running: running.put_card_in()}
    away = (step('say', words='take the card out'), step('wait', seconds=15))
    back = (step('say', words='put the card in'), step('wait', seconds=25))

    def start(name, *steps):
        return its.start(f'unplugged-{name}', step('wait', seconds=30), *steps, on=on,
                         sound_as='usb')
    plain = its._drop(start('plain', play('soft')))  # this card's own, against the usual one
    out = start('install', contour(INSTALL), *away, REMAINS, contour(STATUS), *back,
                play('soft'), contour(STATUS), REMAINS)
    down = its._drop(out)
    wrong = refused(out, 0, 1, 0)
    down = None if down is None else round(down - plain, 2)
    if not is_heard(down):
        wrong.append('not heard when the card is back')
    said = answers(out)
    out = start('remove', contour('bass 0.8', 'movement rings'), REMAINS, *away, contour(REMOVE),
                REMAINS, *back, REMAINS, play('soft'), contour(STATUS))
    turned, *gone = remains(out)
    kept = [one['settings'] for one in (turned, *gone)]
    if not kept[0]:
        wrong.append('no setting is stored where it is looked for')
    wrong += refused(out) + [one for each in gone for one in left({**each, 'settings': 0})]
    after = its._drop(out)
    if after is None or abs(after - plain) > 0.2:
        wrong.append('the tone is not as it was after the removal')
    again = start('again', contour(INSTALL, STATUS, REMOVE), REMAINS)
    wrong += refused(again) + left(remains(again)[0])
    return {'wrong': wrong, 'soft down': down, 'settings, turned, gone and back': kept,
            'said': said + answers(out) + answers(again)}


def other_cards(its):
    """Two cards, of two kinds and of one; a card that leaves the volume to Windows; one with a
    microphone."""
    found, wrong = {}, []
    for sound_as, words in (('two cards', 'install --yes --output High'), ('two alike', None),
                            ('card without volume', INSTALL), ('card with microphone', INSTALL)):
        its.vm.restore('base')
        name = sound_as.replace(' ', '-')
        if words is None:  # both have one name: the default one is meant
            words = INSTALL
        first = its.start(name, step('wait', seconds=60), step('card'), REMAINS, contour(
            STATUS, words, STATUS), REMAINS, sound_as=sound_as)
        heard = its.start(f'{name}-play', step('wait', seconds=30), play('soft', 'soft-bass'),
                          contour(STATUS), sound_as=sound_as)
        half = its.start(f'{name}-half', step('wait', seconds=30), play('bass', level=0.5),
                         sound_as=sound_as)
        gone = its.start(f'{name}-remove', step('wait', seconds=30), contour(REMOVE, STATUS),
                         REMAINS, sound_as=sound_as)
        wrong += [f'{sound_as}: {one}' for one in refused(first) + is_whole(remains(first)[1])
                  + refused(gone) + left(remains(gone)[0])]
        found[sound_as] = {
            'bass': bass(its, heard), 'soft down': its._drop(heard),
            'loud bass at volume 0.5': its.levels(half, BASS),
            'volumes': [one['volume'] for one in remains(first) + remains(gone)],
            'outputs': [one['outputs'] for one in remains(first) + remains(gone)],
            'said': answers(first) + answers(heard) + answers(gone)}
    return {'wrong': wrong, **found}


def makers(its):
    """A maker's effect, named in each way: refused where one of the two would be silent, and else
    both are heard, and the maker's again alone after the removal."""
    found, wrong = {}, []
    for named in (*infs.NAMED, 'every list'):
        word = named.replace(' ', '-')
        silent = named in ('efx', 'postmix')
        its._from_base(False)
        its._install(f'maker-{word}', infs.VENDOR, 'card', named=named)
        out = its.start(f'maker-{word}-install', play('soft'), REMAINS,
                        contour(STATUS, INSTALL), REMAINS)
        vendor = its._drop(out)
        before, found_now = remains(out)
        theirs = before['keys']  # of the certificate that the maker's files are signed with
        found_now['keys'] -= theirs
        wrong += [f'{named}: {one}' for one in
                  refused(out, 0, int(silent)) + (left if silent else is_whole)(found_now)]
        status, install = (said for _, _, said in answers(out))
        # Before the installation, `status` tells what `install` would do.
        if ('Contour can be added here' in status) == silent:
            wrong.append(f'{named}: status and install differ: {status}')
        found[named] = {'maker': vendor, 'said': install.strip()}
        if silent:
            continue
        both = its._drop(its.start(f'maker-{word}-both', play('soft')))
        out = its.start(f'maker-{word}-remove', contour(REMOVE), REMAINS)
        (gone,) = remains(out)
        gone['keys'] -= theirs
        wrong += [f'{named}: {one}' for one in refused(out) + left(gone)]
        after = its._drop(its.start(f'maker-{word}-after', play('soft')))
        found[named] |= {'both': both, 'after': after}
        if not is_heard(both - vendor) or abs(after - vendor) > 0.2:
            wrong.append(f'{named}: {found[named]}')
    return {'wrong': wrong, **found}


def asks(its):
    """A user without rights: Windows' question is refused and then accepted, and the entry of
    "Installed apps" removes all of it."""
    its.vm.restore('base')

    def key(*names):
        def press(running):
            for number, name in enumerate(names):
                running.picture(f'asks-{running.console().count("vtr: ")}-{number}')
                running.key(name)
                time.sleep(5)
        return press
    user = [step('as_user', commands=[words], asks=asked) for words, asked in (
        (INSTALL, 'no'), (INSTALL, 'yes'), (REMOVE, 'no'))]
    out = its.start('asks', *(one for each in user for one in (each, REMAINS)),
                    step('uninstall_entry'), REMAINS,
                    on={'no': key(NO), 'yes': key(YES),
                        'the entry asks': key('y', 'ret', YES, 'ret')})
    refusal, installed, kept, gone = remains(out)
    said = (out / 'as-user.txt').read_text(encoding='utf-8-sig', errors='replace')
    wrong = ([f'without rights: {one}' for one in left(refusal)] + is_whole(installed)
             + is_whole(kept) + [f'by its entry: {one}' for one in left(gone)])
    return {'wrong': wrong, 'said': said, 'pictures': str(out.parent)}


def plants(its):
    """What an unprivileged program can prepare for the one that gets the rights: none of it runs
    with them."""
    its.vm.restore('base')
    out = its.start('plants', step('plant'), step('as_user', commands=[INSTALL], asks='yes'),
                    REMAINS, step('planted'),
                    on={'yes': lambda running: running.key(YES)}, within=25 * 60)

    def lines(name):
        path = out / name
        return path.read_text(encoding='utf-8-sig').splitlines() if path.exists() else []
    planted, control = lines('planted.txt'), lines('control.txt')
    wrong = is_whole(remains(out)[0]) + [f'ran: {one}' for one in planted]
    wrong += [f'the plant does not work with {name}' for name in ('victim.exe', 'powershell.exe')
              if not any(name in one for one in control)]
    said = (out / 'as-user.txt').read_text(encoding='utf-8-sig', errors='replace')
    if 'COR_PROFILER_PATH=' not in said:
        wrong.append('the program did not get the planted environment')
    return {'wrong': wrong, 'control': control, 'said': said}


def playing(its):
    """Installed, turned and removed while a tone plays, and what is heard meanwhile."""
    its.vm.restore('base')
    out = its.start('playing', step('while_it_plays', tone='soft.wav', commands=[
        INSTALL, 'off', 'on', 'movement hits', 'movement still', REMOVE]), REMAINS)
    course = sound.course(out.parent / 'sound.wav', SOFT)
    wrong = refused(out) + left(remains(out)[0])
    heard = levels_of(course)
    # Before, installed, off, on, with movement, without, removed.
    if heard != [-12, -21, -12, -21, -31, -21, -12]:
        wrong.append(f'heard: {heard}')
    return {'wrong': wrong, 'each second': course}


def levels_of(course):
    """The levels, in whole dB, that stay for two seconds or more, one after another."""
    whole_ones = [round(db) for db in course if db is not None]
    stays = [one for one, after in zip(whole_ones, whole_ones[1:]) if one == after]
    return [one for at, one in enumerate(stays) if at == 0 or stays[at - 1] != one]


def asleep(its):
    """Which kinds of sleep the machine has."""
    its.vm.restore('base')
    out = its.start('asleep', step('sleep'))
    return {'said': (out / 'sleep.txt').read_text(errors='replace')}


def steady(course):
    """The pieces of a course in which the beat plays; whether it is as loud in nine of ten, and at
    the end; and the others. A busy host plays some of its 10 ms twice or not at all, and then a
    note rings louder or softer for a moment."""
    whole = [both for both in course if both is not None]
    inner = whole[1:-1]  # the first and the last may be cut

    def middle(pieces):
        return [sorted(each)[len(each) // 2] for each in zip(*pieces)]

    def near(one, other):
        return all(abs(this - that) < 0.3 for this, that in zip(one, other))
    others = [piece for piece in inner if not near(piece, middle(inner))]
    same = near(middle(inner[-9:]), middle(inner))
    return whole, same and len(others) <= len(inner) / 10, others


def hour(its):
    """An hour of beats through Contour with its movement on: their level in each ten seconds, and
    the engine's memory."""
    its.vm.restore('base')
    wrong = refused(its.start('hour-install', contour(INSTALL, 'bass 0.8', 'movement rings'),
                              step('longer')))
    # 55 minutes: a Windows whose trial has ended switches itself off after an hour.
    out = its.start('hour', step('play_long', tone='beat.wav', minutes=55), contour(STATUS),
                    REMAINS, within=80 * 60)
    recording = out.parent / 'sound.wav'
    course = sound.course(recording, BEAT, every=10.0, struck=True)
    recording.with_name('course.json').write_text(json.dumps(course), encoding='utf-8')
    whole_ones, same, others = steady(course)
    if not others:
        recording.unlink()  # 700 MB
    engine = (out / 'engine.txt').read_text(encoding='utf-8-sig').splitlines()
    held = [int(re.search(r'memory (\d+)', line)[1]) for line in engine
            if re.search(r'memory (\d+)', line)]
    # The first and the last may be cut, and the machine starts before the tone does.
    first = next(at for at, both in enumerate(course) if both is not None)
    gaps = course[first:first + len(whole_ones)].count(None)
    if gaps or not same:
        wrong.append('the level changed')
    if not held or held[-1] > held[len(held) // 4] + (1 << 20):
        wrong.append("the engine's memory grew, or is not known")
    return {'wrong': wrong + is_whole(remains(out)[0]), 'tens of seconds': len(whole_ones),
            'gaps': gaps, 'as it hits, as it rings': whole_ones[-2:-1], 'others': others,
            'memory': held[:1] + held[len(held) // 4:len(held) // 4 + 1] + held[-1:]}


PARTS = {
    **{f'beside a vendor named as {named}': lambda its, named=named: beside(its, named)
       for named in (*infs.NAMED, 'every list')},
    'loud bass without an effect': loud,
    'contour.exe: installed and removed': whole,
    'contour.exe: its curves': curves,
    'contour.exe: its movement': movement,
    'contour.exe: its loud level': loudness,
    'contour.exe: cut off': cut_off,
    'contour.exe: the power goes': power,
    'contour.exe: the card begins anew': card_again,
    'contour.exe: the card is taken out': unplugged,
    'contour.exe: other cards': other_cards,
    "contour.exe: beside a maker's effect": makers,
    'contour.exe: without rights': asks,
    'contour.exe: planted files': plants,
    'contour.exe: while it plays': playing,
    'sleep': asleep,
    'contour.exe: an hour': hour,
}


def run(its, only=None):
    """All parts that are not done, or `only` those that are named."""
    for name, do in PARTS.items():
        if only is None or name in only:
            its.part(name, lambda do=do: do(its))


def report(results):
    return '\n'.join(f'{name}: {results.get(name, "not run")}' for name in PARTS)
