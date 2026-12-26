#!/usr/bin/env python3
"""Runs an example that takes a file as a careless reader does: with no name, a directory, an
empty file, half a file, a missing one, and one file under both names.

    tools/usage/careless.py filter_hum json_first       (build them first)
    tools/usage/careless.py --all                       every example whose test gives it a file

What good input is comes from the example's own test: it runs once with a stand-in that notes
each command line, and the files that it names, before it starts the example. Each kind of
command line that succeeded is then repeated with bad input, in a directory that goes away,
without a network. A line for each says:

    bad   half of talk.wav           status 0     talk.wav changed   clean.wav: 1.5 seconds

`bad` is a signal, a run without an end, an input that a refusal or an example that only reads
has changed, a refusal that says nothing, and success with a directory, a missing file, no
name at all or an output that is the input. `look` is a success with an empty or a half file:
only a reader can tell whether the last column says enough. Exits 1 when a line is `bad`."""
import argparse
import json
import os
import pathlib
import re
import shutil
import signal
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
LIMIT = 5  # seconds for a run; an example that serves until it is stopped takes them all
KINDS = 4  # kinds of command line that are repeated for one example
DIRECTORY = 64 << 20  # bytes of a working directory that are copied


def content(path):
    """What a path holds, to compare with later: None when it is gone."""
    if path.is_dir():
        return 'a directory'
    return path.read_bytes() if path.exists() else None


def copy_directory(source, target):
    """Copies the plain files beside an example's input, when the directory is a small one that a
    driver made: a build directory is not."""
    target.mkdir()
    if ROOT in [source, *source.parents]:
        return
    files = [p for p in source.rglob('*') if p.is_file() and not p.is_symlink()]
    if sum(p.stat().st_size for p in files) > DIRECTORY:
        return
    for p in files:
        to = target / p.relative_to(source)
        to.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy(p, to)


def stand_in(notes, program, args):
    """Takes the example's place in its test: notes the command line and its files, then runs
    the example. Returns its status."""
    note = pathlib.Path(tempfile.mkdtemp(dir=notes))
    here = pathlib.Path.cwd()
    copy_directory(here, note / 'files')
    words, inputs = [], []
    for word in args:
        path = pathlib.Path(word)
        if word and path.is_file():
            if path.is_absolute() or '..' in path.parts:
                word = path.name
            word = os.path.normpath(word)
            to = note / 'files' / word
            to.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(path, to)
            if word not in inputs:
                inputs.append(word)
        words.append(word)
    piped = pathlib.Path('/proc/self/fd/0').resolve()
    if piped.is_file():
        shutil.copy(piped, note / 'files' / piped.name)
        piped = piped.name
    else:
        piped = None
    before = {name: content(note / 'files' / name) for name in inputs}
    order = len(os.listdir(notes))
    status = subprocess.run([program, *args], check=False).returncode
    outputs = [os.path.normpath(w) for w in words
               if w and w not in inputs and pathlib.Path(w).is_file()]
    changes = [n for n in inputs if (here / n).exists() and content(here / n) != before[n]]
    if len(changes) < len(inputs): # beside an input that stays, what changes is an old output
        outputs += changes
        inputs = [n for n in inputs if n not in changes]
        changes = []
    text = {'program': program, 'words': words, 'inputs': inputs, 'stdin': piped,
            'outputs': outputs, 'changes': changes, 'status': status, 'order': order}
    (note / 'note.json').write_text(json.dumps(text))
    return status if status >= 0 else 128 - status


def kinds(notes, good=(0,)):
    """The noted command lines that took a file and ended with a status in `good`, one of each
    kind."""
    found = {}
    lines = []
    for path in pathlib.Path(notes).glob('*/note.json'):
        lines.append({**json.loads(path.read_text()), 'files': path.parent / 'files'})
    for line in sorted(lines, key=lambda n: n['order']):
        if line['status'] not in good or not (line['inputs'] or line['stdin']):
            continue
        shape = tuple('<' if w in line['inputs'] else '>' if os.path.normpath(w)
                      in line['outputs'] else w if w.isalpha() else '.' for w in line['words'])
        found.setdefault((shape, bool(line['stdin'])), line)
    return list(found.values())[:KINDS]


def trials(line):
    """(what is wrong, its kind, the words, the file for standard input, what to do to the
    files) for each careless run of a command line."""
    words, files = line['words'], line['inputs']

    def instead(old, new):
        return [new if w == old or os.path.normpath(w) == old else w for w in words]

    def folder(name):
        def change(root):
            (root / name).unlink()
            (root / name).mkdir()
        return change

    def shorter(name, part):
        def change(root):
            whole = (root / name).read_bytes()
            (root / name).write_bytes(whole[:int(len(whole) * part)])
        return change

    def nothing(root): # a name that the example takes by default is not there either
        shutil.rmtree(root)
        root.mkdir()

    if files:
        yield 'no name', 'none', [], None, nothing
    for name in files + ([line['stdin']] if line['stdin'] else []):
        # Programs that read lines take a directory on standard input for an empty file.
        yield ('a directory for ' + name, 'directory' if name in files else 'empty', words,
               line['stdin'], folder(name))
        yield 'an empty ' + name, 'empty', words, line['stdin'], shorter(name, 0)
        yield 'half of ' + name, 'half', words, line['stdin'], shorter(name, 0.5)
        if name in files:
            yield ('no file ' + name, 'missing', instead(name, 'no-such-file'), line['stdin'],
                   None)
    for output in line['outputs'][:1]:
        for name in files[:1]:
            yield 'both are ' + name, 'same', instead(output, name), line['stdin'], None
            yield 'and as ./' + name, 'same', instead(output, './' + name), line['stdin'], None
            yield ('and by a link', 'same', instead(output, 'another-name'), line['stdin'],
                   lambda root, name=name: (root / 'another-name').symlink_to(root / name))


def verdict(kind, status, changed, by_design, said):
    """`bad`, `look` or `ok` for one run; `status` is None for one that did not end."""
    if status is None:
        return 'look' if kind == 'none' else 'bad'
    if status < 0 or (changed and (status != 0 or not by_design)):
        return 'bad'
    if status != 0: # with an exception's own text, `std::bad_alloc`, nobody finds the file
        return 'ok' if said and not said.startswith('std::') else 'bad'
    return 'look' if kind in ('empty', 'half') else 'bad'


def alone():
    """The words before a command that leave it no network but its own, or none where the system
    does not allow that."""
    words = ['unshare', '--map-root-user', '--net']
    if shutil.which('unshare') and subprocess.run(
            [*words, 'true'], stderr=subprocess.DEVNULL, check=False).returncode == 0:
        return words
    return []


def run(line, trial, prefix):
    """Runs one trial; (verdict, status in words, what changed, the last line it said)."""
    what, kind, words, stdin, change = trial
    with tempfile.TemporaryDirectory() as directory:
        root = pathlib.Path(directory) / 'files'
        shutil.copytree(line['files'], root)
        if change:
            change(root)
        before = {n: content(root / n) for n in line['inputs']}
        # The shell opens a directory for standard input too; reading it then fails.
        fd = os.open(root / stdin if stdin else os.devnull, os.O_RDONLY)
        process = subprocess.Popen([*prefix, line['program'], *words], cwd=root, stdin=fd,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        os.close(fd)
        try:
            said, _ = process.communicate(timeout=LIMIT)
            status = process.returncode
        except subprocess.TimeoutExpired:
            process.kill()
            said, _ = process.communicate()
            status = None
        changed = [n for n in line['inputs'] if content(root / n) != before[n]]
    said = '\n'.join(s for s in said.decode('utf-8', 'replace').splitlines()
                     if any(c.isalnum() for c in s))
    by_design = set(changed) <= set(line['changes'])
    shown = ('no end' if status is None else signal.Signals(-status).name if status < 0
             else 'status %d' % status)
    return (verdict(kind, status, changed, by_design, said), shown,
            ', '.join(changed) + ' changed' if changed else '',
            said.splitlines()[-1] if said else '(says nothing)')


def tests(preset):
    """{example: its test's command and directory} of a preset."""
    out = subprocess.run(['ctest', '--test-dir', ROOT / 'build' / preset,
                          '--show-only=json-v1'], capture_output=True, text=True, check=True)
    found = {}
    for test in json.loads(out.stdout)['tests']:
        name = test['name'].removesuffix('_runs')
        if name == test['name'] or 'command' not in test:
            continue
        where = [p['value'] for p in test['properties'] if p['name'] == 'WORKING_DIRECTORY']
        found[name] = test['command'], where[0] if where else '.'
    return found


def takes_words():
    """The examples in the tree whose source reads its command line or standard input."""
    out = subprocess.run(['git', 'grep', '-lE', r'argv\[|std::cin|stdin|STDIN_FILENO', '--',
                          '*/examples/*.cpp'], cwd=ROOT, capture_output=True, text=True,
                         check=True)
    return {pathlib.Path(p).stem for p in out.stdout.split()}


def example(name, command, where, prefix):
    """Tries one example and prints its lines; how many are bad, or None without a file."""
    places = [i for i, w in enumerate(command) if os.path.basename(w) == name]
    if not places or not os.path.exists(command[places[-1]]):
        print('%s: not built (tools/check.py build -p PRESET %s)' % (name, name))
        return 1
    program = command[places[-1]]
    bad = 0
    with tempfile.TemporaryDirectory() as directory:
        notes = pathlib.Path(directory) / 'notes'
        notes.mkdir()
        shim = pathlib.Path(directory) / name
        shim.write_text('#!/bin/sh\nexec "%s" "%s" --stand-in "%s" "%s" "$@"\n' % (
            sys.executable, os.path.abspath(__file__), notes, program))
        shim.chmod(0o755)
        test = [str(shim) if w == program else w for w in command]
        with subprocess.Popen(test, cwd=where, stdin=subprocess.DEVNULL,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                              start_new_session=True) as process:
            try:
                process.wait(timeout=30)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGKILL)
                print('%s: its test did not end with the stand-in in its place' % name)
        # A test that expects another status shows a file that is refused among good ones.
        expected = [int(b) for a, b in zip(command, command[1:]) if a == '--status']
        found = kinds(notes, (0, *expected))
        for line in found:
            shown = ' '.join(line['words']) + (' < ' + line['stdin'] if line['stdin'] else '')
            print('%s %s' % (name, shown.strip()))
            for trial in trials(line):
                result, status, changed, said = run(line, trial, prefix)
                bad += result == 'bad'
                said = re.sub(r'\s+', ' ', said)
                print('  %-4s  %-28s %-9s %s %s' % (result, trial[0], status, changed,
                                                    said[:100]))
    return bad if found else None


def main(argv):
    if argv[:1] == ['--stand-in']:
        return stand_in(argv[1], argv[2], argv[3:])
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n', maxsplit=1)[0])
    parser.add_argument('names', nargs='*', metavar='NAME')
    parser.add_argument('--all', action='store_true', help='every example that takes a file')
    parser.add_argument('-p', '--preset', default='linux-gcc')
    options = parser.parse_args(argv)
    if bool(options.names) == options.all:
        parser.error('name an example, or --all')
    known = tests(options.preset)
    names = options.names or sorted(takes_words() & known.keys())
    prefix = alone()
    if not prefix:
        print('careless: no network namespace here; the examples see the real network')
    bad, without = 0, []
    for name in names:
        if name not in known:
            print('%s: no test %s_runs in %s' % (name, name, options.preset))
            bad += 1
            continue
        count = example(name, *known[name], prefix)
        if count is None:
            without.append(name)
        else:
            bad += count
    if without:
        print('no file in the test of:', ' '.join(without))
    print('careless: %d bad' % bad)
    # A name that was asked for and could not be tried is no pass.
    return 1 if bad or (options.names and without) else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
