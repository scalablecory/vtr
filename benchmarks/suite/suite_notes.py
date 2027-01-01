"""The files in a folder of the suite: how a note is kept and read, and what is told from one."""
import contextlib
import hashlib
import json
import os

import suite_page


class Cannot(Exception):
    """The text is for a person."""


def digest(name):
    with open(name, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def keep_json(name, value):
    """In one step, so that a file that is there is whole."""
    with open(name + '.new', 'w', encoding='utf-8') as f:
        json.dump(value, f, indent=1)
    os.replace(name + '.new', name)


def read_json(name):
    """None: it is not there."""
    try:
        with open(name, encoding='utf-8') as f:
            return json.load(f)
    except FileNotFoundError:
        return None
    except ValueError as why:
        raise Cannot('%s is damaged: %s' % (name, why)) from None


def remove(*names):
    for name in names:
        with contextlib.suppress(FileNotFoundError):
            os.remove(name)


def last_line(name):
    with open(name, encoding='utf-8', errors='replace') as f:
        return (f.read().strip().splitlines() or ['it said nothing'])[-1]


def load_failed(file):
    """Why the numbers of a load are no measurement of the server; empty: they are, or the load
    says itself why it has none."""
    load = file['loads'][0]
    # First, since requests get lost for want of these connections.
    if why := suite_page.compare.not_all_open(load) or ended_or_wrong(load):
        return why
    if load['failed']:
        return 'the load tool found: ' + ('; '.join(load['doubts']) or 'a failure')
    return suite_page.compare.nothing_answered(load)


def ended_or_wrong(load):
    """What a piece of a warm-up may not be either. One way may answer nothing in it: a cold server
    is slow, and its number is on no page."""
    if load.get('ended'):
        return 'it ended: ' + load['ended']
    wrong = sum(run['went_wrong'] for run in load['runs'])
    return '%d requests went wrong' % wrong if wrong else ''


def collector_of(program, processors):
    """Which garbage collector .NET uses for it, by the file beside the program. Empty for others,
    which have none. On one processor .NET leaves the collector for servers out."""
    told = read_json(os.path.splitext(program)[0] + '.runtimeconfig.json')
    if told is None:
        return ''
    config = told['runtimeOptions'].get('configProperties', {})
    collector = 'the garbage collector for workstations'
    if config.get('System.GC.Server'):
        collector = 'the garbage collector for servers' if processors > 1 else (
            'set to the garbage collector for servers, in whose place .NET takes the one for '
            'workstations on one processor')
    return collector


def about(noted, known):
    """The lines on a server: `noted` is what the folder has of the program that was measured,
    `known` what judged.json says of it (README.md of load/, "Who says that it is fair")."""
    if noted['collector']:
        yield noted['collector']
    yield 'started with ' + (' '.join([*('%s=%s' % each for each in noted['environment'].items()),
                                       *noted['arguments']]) or 'no settings of ours')
    if noted.get('note'):
        yield noted['note']
    same = known.get('sources') == noted['sources']
    settings = known.get('settings', 'nobody has noted its other settings')
    yield settings if same or not known else (
        'its other settings were noted for sources that have changed since: ' + settings)
    judged = known.get('judged')
    if noted['ours']:
        yield "written by vtr's own authors, who made this page too"
    if not judged:
        yield 'NOT JUDGED: nobody has said yet that it is a fair implementation'
    elif not same:
        yield 'NOT JUDGED as it is here: its sources have changed since %s judged it on %s' % (
            judged['by'], judged['on'])
    else:
        # Of vtr its libraries belong to it too, and `sources` does not see them.
        at = ', at the commit %s' % judged['commit'] if 'commit' in judged else ''
        yield 'Is it a fair implementation? Judged by %s on %s%s: %s' % (
            judged['by'], judged['on'], at, judged['says'])
        yield from ('- ' + wart for wart in judged.get('warts', ()))
