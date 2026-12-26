#!/usr/bin/env python3
"""Runs an example that takes a file as a careless reader does: with no name, a directory, an
empty file, half a file, a missing one, and one file under both names.

    tools/usage/careless.py filter_hum json_first       (build them first)
    tools/usage/careless.py --all                       every example whose test gives it a file

What good input is comes from the example's own test: it runs once with a stand-in that notes
each command line, and the files that it names, before it starts the example. Each kind of
command line that succeeded is run again as it was, and then with bad input, each time in a
directory that goes away, without a network. A line for each says:

    bad   half of talk.wav           status 0     talk.wav changed   clean.wav: 1.5 seconds

`bad` is a signal, a run without an end, an input that a refusal or an example that only reads
has changed, an old output that a refusal has changed, a refusal that says nothing, and success
with a directory, a missing file, no name at all or an output that is the input. `look` is a
success with an empty or a half file: only a reader can tell whether the last column says
enough. `untested` is a command line that does not succeed again here (it wants a network, or
what its test made elsewhere), so that a refusal of bad input would say nothing.

Not tried: files that the example finds without being told their names, and what a driver writes
into a pipe. Exits 1 when a line is `bad`, or when an example that was named is not tested."""
import argparse
import ctypes
import json
import os
import pathlib
import re
import resource
import shutil
import signal
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
LIMIT = 5  # seconds for a run; an example that serves until it is stopped takes them all
KINDS = 4  # kinds of command line that are repeated for one example
DIRECTORY = 64 << 20  # bytes of a working directory that are copied
WRITTEN = 256 << 20  # bytes that a run may write into one file, what it says included
PR_SET_PDEATHSIG = 1  # linux/prctl.h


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


def inside(word, taken):
    """A path as a trial's directory has it: one that leads elsewhere becomes a name, and one
    that no other path in `taken` has."""
    path = pathlib.Path(word)
    if not path.is_absolute() and '..' not in path.parts:
        return os.path.normpath(word)
    name, number = path.name, 2
    while taken.get(name, path) != path:
        name = '%d-%s' % (number, path.name)
        number += 1
    taken[name] = path
    return name


def end_with_parent():
    """In a new process: a driver that kills the stand-in means the example."""
    ctypes.CDLL(None).prctl(PR_SET_PDEATHSIG, signal.SIGKILL)


def stand_in(notes, program, args):
    """Takes the example's place in its test: notes the command line and its files, then runs
    the example. Returns its status."""
    note = pathlib.Path(tempfile.mkdtemp(dir=notes))
    here = pathlib.Path.cwd()
    copy_directory(here, note / 'files')
    words, inputs, taken = list(args), [], {}
    for i, word in enumerate(args):
        path = pathlib.Path(word)
        if word and path.is_file():
            words[i] = inside(word, taken)
            to = note / 'files' / words[i]
            to.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(path, to)
            if words[i] not in inputs:
                inputs.append(words[i])
    piped = pathlib.Path('/proc/self/fd/0').resolve()
    if piped.is_file():
        shutil.copy(piped, note / 'files' / piped.name)
        piped = piped.name
    else:
        piped = None
    before = {name: content(note / 'files' / name) for name in inputs}
    order = len(os.listdir(notes))
    text = {'program': program, 'words': words, 'inputs': inputs, 'stdin': piped,
            'outputs': [], 'changes': [], 'status': None, 'order': order}
    (note / 'note.json').write_text(json.dumps(text))  # stays so when the driver kills it
    status = subprocess.run([program, *args], check=False, preexec_fn=end_with_parent).returncode
    changes, outputs = [], []
    for i, word in enumerate(args):
        path = here / word
        if words[i] in inputs:
            if path.exists() and content(path) != before[words[i]] and words[i] not in changes:
                changes.append(words[i])
        elif word and path.is_file():
            words[i] = inside(word, taken)
            outputs.append(words[i])
    if len(changes) < len(inputs):  # beside an input that stays, what changes is an old output
        outputs += changes
        inputs = [n for n in inputs if n not in changes]
        changes = []
    text.update(words=words, inputs=inputs, outputs=outputs, changes=changes, status=status)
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
    return list(found.values())


def without(line, name):
    """The command line without one of its inputs."""
    return {**line, 'words': [w for w in line['words'] if w != name],
            'inputs': [n for n in line['inputs'] if n != name]}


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

    def nothing(root):  # a name that the example takes by default is not there either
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
    for output in line['outputs']:
        for name in files:
            yield 'both are ' + name, 'same', instead(output, name), line['stdin'], None
            yield 'and as ./' + name, 'same', instead(output, './' + name), line['stdin'], None
            yield ('and by a link', 'same', instead(output, 'another-name'), line['stdin'],
                   lambda root, name=name: (root / 'another-name').symlink_to(root / name))


def verdict(kind, status, changed, by_design, said):
    """`bad`, `look` or `ok` for one run; `status` is None for one that did not end."""
    if status is None:
        return 'look' if kind == 'none' else 'bad'
    if status < 0 or 'Sanitizer: ' in said or (changed and (status != 0 or not by_design)):
        return 'bad'
    if status != 0:  # with an exception's own text, `std::bad_alloc`, nobody finds the file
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


def end(process):
    """Ends what a command started and left behind, and then the command."""
    try:
        os.killpg(process.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    process.wait()


def bounded():
    """In a new process: no file grows without an end, and a crash is not dumped. A program that
    takes dumps (WSL's) can hold the process for longer than LIMIT; the limit 1 keeps it out,
    where 0 does not (core(5))."""
    resource.setrlimit(resource.RLIMIT_FSIZE, (WRITTEN, WRITTEN))
    resource.setrlimit(resource.RLIMIT_CORE, (1, 1))


def run(line, trial, prefix):
    """Runs one trial; (status, None for a run without an end; what changed; what it said)."""
    _, _, words, stdin, change = trial
    with tempfile.TemporaryDirectory() as directory:
        root, home = pathlib.Path(directory) / 'files', pathlib.Path(directory) / 'home'
        shutil.copytree(line['files'], root)
        home.mkdir()
        if change:
            change(root)
        watched = line['inputs'] + [n for n in line['outputs'] if (root / n).exists()]
        before = {n: content(root / n) for n in watched}
        # The shell opens a directory for standard input too; reading it then fails.
        fd = os.open(root / stdin if stdin else os.devnull, os.O_RDONLY)
        with open(pathlib.Path(directory) / 'said', 'w+b') as out:
            process = subprocess.Popen(
                [*prefix, line['program'], *words], cwd=root, stdin=fd, stdout=out,
                stderr=subprocess.STDOUT, start_new_session=True, preexec_fn=bounded,
                env={**os.environ, 'HOME': str(home), 'TMPDIR': str(home)})
            os.close(fd)
            try:
                status = process.wait(timeout=LIMIT)
            except subprocess.TimeoutExpired:
                status = None
            end(process)
            out.seek(max(0, out.seek(0, os.SEEK_END) - (1 << 20)))
            said = out.read()
        changed = [n for n in watched if content(root / n) != before[n]]
    said = '\n'.join(s for s in said.decode('utf-8', 'replace').splitlines()
                     if any(c.isalnum() for c in s))
    return status, changed, said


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
    out = subprocess.run(['git', 'grep', '-lE', r'\bargv\b|std::cin|stdin|STDIN_FILENO', '--',
                          '*/examples/*.cpp'], cwd=ROOT, capture_output=True, text=True,
                         check=True)
    return {pathlib.Path(p).stem for p in out.stdout.split()}


def note_lines(name, command, where, directory):
    """Runs an example's test with the stand-in in the example's place. Returns the notes."""
    notes = pathlib.Path(directory) / 'notes'
    notes.mkdir()
    program = [w for w in command if os.path.basename(w) == name][-1]
    shim = pathlib.Path(directory) / name
    shim.write_text('#!/bin/sh\nexec "%s" "%s" --stand-in "%s" "%s" "$@"\n' % (
        sys.executable, os.path.abspath(__file__), notes, program))
    shim.chmod(0o755)
    test = [str(shim) if w == program else w for w in command]
    process = subprocess.Popen(test, cwd=where, stdin=subprocess.DEVNULL,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                               start_new_session=True)
    try:
        if process.wait(timeout=30) != 0:
            print('%s: its test fails with the stand-in in its place' % name)
    except subprocess.TimeoutExpired:
        print('%s: its test did not end with the stand-in in its place' % name)
    end(process)
    return notes


def good_line(line, prefix):
    """The command line, or that without one file that its test shows refused, when it succeeds
    in a trial's directory. Prints what it did to a file that was there. None when it fails."""
    for tried in [line, *(without(line, n) for n in line['inputs'])]:
        if not (tried['inputs'] or tried['stdin']):
            continue
        whole = 'as in its test', 'good', tried['words'], tried['stdin'], None
        status, changed, said = run(tried, whole, prefix)
        if tried is line:
            first = 'no end' if status is None else 'status %d' % status, said
        if status == 0:
            if changed:
                print('  %-4s  %-28s %-9s %s changed' % ('look', whole[0], 'status 0',
                                                         ', '.join(changed)))
            return tried
    print('  untested: here it ends with %s: %s' % (first[0], (first[1].splitlines() or [''])[-1]))
    return None


def example(name, command, where, prefix):
    """Tries one example and prints its lines; how many are bad, or None when nothing was tried."""
    if not any(os.path.basename(w) == name and os.path.exists(w) for w in command):
        print('%s: not built (tools/check.py build -p PRESET %s)' % (name, name))
        return 1
    bad, tried = 0, False
    with tempfile.TemporaryDirectory() as directory:
        notes = note_lines(name, command, where, directory)
        # A test that expects another status shows a file that is refused among good ones.
        expected = [int(b) for a, b in zip(command, command[1:]) if a == '--status']
        found = kinds(notes, (0, *expected))
        if len(found) > KINDS:
            print('%s: %d more kinds of command line are not tried' % (name, len(found) - KINDS))
        for noted in found[:KINDS]:
            shown = ' '.join(noted['words']) + (' < ' + noted['stdin'] if noted['stdin'] else '')
            print('%s %s' % (name, shown.strip()))
            line = good_line(noted, prefix)
            for trial in trials(line) if line else ():
                tried = True
                status, changed, said = run(line, trial, prefix)
                result = verdict(trial[1], status, changed, set(changed) <=
                                 set(line['changes'] + line['outputs']), said)
                bad += result == 'bad'
                state = ('no end' if status is None else signal.Signals(-status).name
                         if status < 0 else 'status %d' % status)
                last = re.sub(r'\s+', ' ', said.splitlines()[-1] if said else '(says nothing)')
                print('  %-4s  %-28s %-9s %s %s' % (
                    result, trial[0], state,
                    ', '.join(changed) + ' changed' if changed else '', last[:100]))
    return bad if tried else None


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
    bad, untested = 0, []
    for name in names:
        if name not in known:
            print('%s: no test %s_runs in %s' % (name, name, options.preset))
            bad += 1
            continue
        count = example(name, *known[name], prefix)
        if count is None:
            untested.append(name)
        else:
            bad += count
    if untested:
        print('not tested, for want of a command line with a file that succeeds here:',
              ' '.join(untested))
    print('careless: %d bad' % bad)
    # A name that was asked for and could not be tried is no pass.
    return 1 if bad or (options.names and untested) else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
