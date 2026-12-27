#!/usr/bin/env python3
"""Runs an example as a careless reader does: with no name, a directory, an empty or a missing
file, half of one, and with a disk that is full.

    tools/usage/careless.py filter_hum json_first
    tools/usage/careless.py drive   (a component: as --component drive)
    tools/usage/careless.py --all
    tools/usage/careless.py --component wav,flash [--since origin/main]
                                    (their examples, or those whose source or test changed)

It builds the examples first, and runs the tests that make their input. What good input is comes
from the example's own test: it runs once with a stand-in that notes each command line, the files
that it names, and what comes through a pipe. Each kind of command line that succeeded is run again
as it was, and then carelessly, each time in a directory that goes away: the only one that it can
write in, without a network. A line for each says:

    bad   half of talk.wav           status 0     talk.wav changed   clean.wav: 1.5 seconds

What is tried (tools/usage/careless_trials.py):
  files     no name at all; a directory, an empty file, half of one and none for each; an output
            in a folder that is not there; the input as the output, by its name, as ./name and
            by a link; all of them as ./name, and in another folder
  words     one too many; an empty one; `1,5` and `10x` for a number
  a pipe    empty, half, without its last line end, a line of 5000 characters, in two pieces
  output    /dev/full; a limit on a file's size, as on a full disk; the same command twice, and
            after the full disk
  its own   files that it finds or makes without being told (a key, a box): empty, half, a
            directory, as the input; somebody else's file, and the input, by the name of one
            that it makes

`bad` is a signal, a run without an end, a file that a refusal or an example that only reads has
changed, a refusal that says nothing, success with what is not there, with a directory, or with
`1,5` read as 1, output lost with success, half a file left behind by a full disk, and a good
command that fails or writes something else when it is spelled otherwise, comes in pieces, or
comes after a failure. `look` is what only a reader can judge, by the last column: a success with
half of a file, a refusal that left files, a second run that wrote something else. `untested` is a
command line that does not succeed again here (it wants a network, or what its test made
elsewhere), so that a refusal of bad input would say nothing. The last list names all that was
not tried, each with its reason. `lost` behind a file says that it was not written as in a good
run, though the example ended with 0; `stdout lost`, the same of what it printed.

`open` is a bad line that is known: tools/usage/careless_known.json has each with the reason why it
stays, and the commit that repairs one takes it out. --bad prints the bad lines alone, as
`check.py gate` runs it over a component's changed examples, with --seconds, which count from the
end of the build; a run that took 10 s more than that says how long each of its parts took. A
program that tells a story, and takes no word and no input and writes no file, is run once: nothing
depends on its output, so it needs no vtr::end_of_output. The last line counts it as not tried.

Not tried: a path inside a word (--in=FILE), a directory as an input, files in directories below
its own that the example finds by itself, a line of input that answers what the example said, and
two runs at once. An example that is meant to replace its input is called `bad` for it. The run of
the test itself is as free as any run of it.

Exits 1 when a line is `bad`, when a known one no longer is, when an example that was named is not
tried, or when something still ran at the end; 2 when nothing could be run: the examples do not
build, or a mutation run is changing the sources. An example of a component that cannot be tried
here is listed and no failure, nor is a component without an example that changed, nor an example
that takes nothing."""
import argparse
import contextlib
import ctypes
import io
import json
import multiprocessing
from multiprocessing import connection
import os
import pathlib
import re
import shutil
import signal
import subprocess
import sys
import stat
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import careless_examples  # noqa: E402
from careless_trials import (  # noqa: E402
    CLOCK, MARK, PR_SET_PDEATHSIG, Good, Trial, alone, end, left, left_running, lost, run, trials,
    verdict)
import careless_report  # noqa: E402
from careless_report import escaped  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parents[2]
NO_TIME = 'no time was left'
KINDS = 4  # kinds of command line that are repeated for one example
JOBS = 3  # examples at a time
OVER = 10  # seconds that a run may take beside its limit without saying which part took them
FORK = multiprocessing.get_context('fork')
DIRECTORY = 64 << 20  # bytes of a working directory that are copied
SILENT = ('one that takes no word and no input, and writes no file: it tells its story to a '
          'person, and needs no end_of_output')


def copy_directory(source, target):
    """Copies the directories and plain files beside an example's input, when the directory is one
    that a driver made: a build directory is not. Returns whether they are too much for that."""
    target.mkdir()
    if ROOT in [source, *source.parents]:
        return False
    paths = [p for p in source.rglob('*') if not p.is_symlink()]
    if sum(p.stat().st_size for p in paths if p.is_file()) > DIRECTORY:
        return True
    for p in paths:
        to = target / p.relative_to(source)
        (to if p.is_dir() else to.parent).mkdir(parents=True, exist_ok=True)
        if p.is_file():
            shutil.copy(p, to)
    return False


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


def pass_on(process, heard):
    """Passes standard input on to the example as it comes, and keeps it."""
    while part := os.read(0, 1 << 16):
        heard.append(part)
        try:
            process.stdin.write(part)
            process.stdin.flush()
        except OSError:  # it reads no more
            return
    with contextlib.suppress(OSError):
        process.stdin.close()


def written(path):
    """What changes when a file is written, with the same bytes too."""
    about = path.stat()
    return about.st_mtime_ns, about.st_size, about.st_ino


def stand_in(notes, program, args):
    """Takes the example's place in its test: notes the command line and its files, then runs
    the example. Returns its status."""
    note = pathlib.Path(tempfile.mkdtemp(dir=notes))
    here = pathlib.Path.cwd()
    too_much = copy_directory(here, note / 'files')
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
    source, stdin = pathlib.Path('/proc/self/fd/0'), None
    if stat.S_ISREG(os.fstat(0).st_mode):  # opened again: it may have no name any more
        stdin = source.resolve().name if source.resolve().is_file() else 'what-came'
        with open(source, 'rb') as whole, open(note / 'files' / stdin, 'wb') as to:
            whole.seek(os.lseek(0, 0, os.SEEK_CUR))
            shutil.copyfileobj(whole, to)
    piped = source.is_fifo()
    before = {i: written(here / word) for i, word in enumerate(args) if words[i] in inputs}
    order = len(os.listdir(notes))
    text = {'program': program, 'words': words, 'inputs': inputs, 'stdin': stdin, 'piped': piped,
            'outputs': [], 'changes': [], 'status': None, 'order': order, 'too_much': too_much}
    (note / 'note.json').write_text(json.dumps(text))  # stays so when the driver kills it
    process = subprocess.Popen([program, *args], preexec_fn=end_with_parent,
                               stdin=subprocess.PIPE if piped else None)
    heard = []
    if piped:
        threading.Thread(target=pass_on, args=(process, heard), daemon=True).start()
    status = process.wait()
    if heard:
        text['stdin'] = 'what-came'
        (note / 'files' / 'what-came').write_bytes(b''.join(heard))
    changes, outputs = [], []
    for i, word in enumerate(args):
        path = here / word
        if words[i] in inputs:
            if path.exists() and written(path) != before[i] and words[i] not in changes:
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
    """The noted command lines that ended with a status in `good`, one of each kind."""
    found = {}
    lines = []
    for path in pathlib.Path(notes).glob('*/note.json'):
        lines.append({**json.loads(path.read_text()), 'files': path.parent / 'files'})
    for line in sorted(lines, key=lambda n: n['order']):
        if line['status'] not in good:
            continue
        shape = tuple('<' if w in line['inputs'] else '>' if os.path.normpath(w)
                      in line['outputs'] else w if re.fullmatch('-{0,2}[A-Za-z][A-Za-z-]*', w)
                      else '.' for w in line['words'])
        found.setdefault((shape, bool(line['stdin'])), line)
    return list(found.values())


def without(line, name):
    """The command line without one of its inputs."""
    return {**line, 'words': [w for w in line['words'] if w != name],
            'inputs': [n for n in line['inputs'] if n != name]}


def note_lines(name, command, where, directory, prefix):
    """Runs an example's test with the stand-in in the example's place. Returns the notes, and
    what went wrong, or None."""
    notes = pathlib.Path(directory) / 'notes'
    notes.mkdir()
    program = [w for w in command if os.path.basename(w) == name][-1]
    shim = pathlib.Path(directory) / name
    shim.write_text('#!/bin/sh\nexec "%s" "%s" --stand-in "%s" "%s" "$@"\n' % (
        sys.executable, os.path.abspath(__file__), notes, program))
    shim.chmod(0o755)
    test = [str(shim) if w == program else w for w in command]
    home = pathlib.Path(directory) / 'home'
    home.mkdir()
    # Processes of its own, so that nothing of it is left; its files are its own affair, as in
    # any run of the test.
    cage = ['unshare', '--map-current-user', '--pid', '--fork', '--kill-child', '--mount-proc']
    process = subprocess.Popen([*(cage if prefix else []), *test], cwd=where,
                               stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, start_new_session=True,
                               env={**os.environ, 'HOME': str(home)})
    wrong = None
    try:
        if process.wait(timeout=30) != 0:
            wrong = 'its test fails with the stand-in in its place'
    except subprocess.TimeoutExpired:
        wrong = 'its test did not end with the stand-in in its place'
    end(process)
    if wrong:
        print('%s: %s' % (name, wrong))
    return notes, wrong


def good_line(line, prefix, directory, shown):
    """The command line, or that without one file that its test shows refused, when it succeeds
    in a trial's directory, and what it does there; then None, or None twice and why there is
    nothing to try. Prints it as `shown`, and what it did to a file that was there."""
    for tried in [line, *(without(line, n) for n in line['inputs'] if len(line['words']) > 1)]:
        whole = Trial('as in its test', 'good', tried['words'], tried['stdin'])
        after = pathlib.Path(tempfile.mkdtemp(dir=directory)) / 'after'
        result = run(tried, whole, prefix, after)
        if tried is line:
            first = ('no end' if result.status is None else 'status %d' % result.status,
                     result.said)
        if result.status == 0:
            if not (tried['words'] or tried['stdin'] or result.files or result.passing or
                    result.changed):
                return None, None, SILENT
            print(shown)
            if result.changed:
                print('  %-4s  %-28s %-9s %s changed' % ('look', whole.what, 'status 0',
                                                         ', '.join(result.changed)))
            again = run(tried, whole, prefix)
            return tried, Good(result.out, result.files, result.read, result.passing, after,
                               again.out == result.out, again.files == result.files), None
    why = 'here it ends with %s: %s%s' % (
        first[0], escaped((first[1].splitlines() or ['(says nothing)'])[-1]),
        ' (without the files beside it, more than %d MiB)' % (DIRECTORY >> 20)
        if line['too_much'] else '')
    print('%s\n  untested: %s' % (shown, why))
    return None, None, why


def one(line, trial, prefix, good):
    """Runs one trial: (what is said of it, what it did). A difference that is only the time of
    day is none."""
    result = run(line, trial, prefix, names=good.files)
    judged = verdict(trial, result, good, line)
    if judged == 'bad' and trial.kind in ('pieces', 'path') and result.status == 0:
        time.sleep(CLOCK)
        later = run(line, Trial('', '', line['words'], line['stdin']), prefix)
        if (later.out, later.files) != (good.out, good.files):
            judged = 'look'
    return judged, result


def example(name, command, where, prefix, known=None):
    """Tries one example and prints its lines. Returns how many are bad, or None when nothing was
    tried, [(what was not tried, why)], and the trials of `known`, {trial: why it stays bad}, that
    were bad: these are no part of the count."""
    if not any(os.path.basename(w) == name and os.path.exists(w) for w in command):
        return None, [(name, 'its test runs no program of that name')], set()
    bad, tried, untried, still = 0, False, [], set()
    with tempfile.TemporaryDirectory() as directory:
        notes, wrong = note_lines(name, command, where, directory, prefix)
        # A test that expects another status shows a file that is refused among good ones.
        expected = [int(b) for a, b in zip(command, command[1:]) if a == '--status']
        found = kinds(notes, (0, *expected))
        if wrong:
            untried.append((name, wrong + (', so perhaps not all of it was seen' if found else '')))
        elif not found:
            untried.append((name, 'its test shows no command line that succeeds'))
        for noted in found:
            shown = ' '.join(noted['words']) + (' < ' + noted['stdin'] if noted['stdin'] else '')
            shown = escaped(('%s %s' % (name, shown.strip())).rstrip())
            if noted in found[KINDS:]:
                untried.append((shown, 'after %d other kinds of command line' % KINDS))
                continue
            line, good, why = good_line(noted, prefix, directory, shown)
            if why:
                untried.append((shown, why))
            for trial in trials(line, good, prefix) if line else ():
                tried = True
                judged, result = one(line, trial, prefix, good)
                if judged == 'bad' and trial.what in (known or {}):
                    judged = 'open'
                    still.add(trial.what)
                bad += judged == 'bad'
                status = result.status
                state = ('no end' if status is None else signal.Signals(-status).name
                         if status < 0 else 'status %d' % status)
                last = result.said.splitlines()[-1] if result.said else '(says nothing)'
                files = [', '.join(names) + what for names, what in (
                    (result.changed, ' changed'), (left(trial, result, good), ' left'),
                    (lost(trial, result, good), ' lost')) if names]
                print('  %-4s  %-28s %-9s %s %s' % (
                    judged, escaped(trial.what), state, escaped(', '.join(files)),
                    escaped(re.sub(r'\s+', ' ', last)[:100])))
    return bad if tried else None, untried, still


def in_turn(job):
    """One example, in a process of its own: (what it printed, what example() returned)."""
    with contextlib.redirect_stdout(io.StringIO()) as out:
        result = example(*job)
    return out.getvalue(), result


def answer(job, to, whole):
    """In a process of its own: sends what in_turn() returns, or raised, to the one that waits.
    Files go under `whole`."""
    tempfile.tempdir = whole
    try:
        to.send(in_turn(job))
    except Exception as e:  # pylint: disable=broad-exception-caught
        to.send(RuntimeError('%s: %r' % (job[0], e)))


class Parts:
    """What each part of a run took."""

    def __init__(self):
        self.began = self.last = time.monotonic()
        self.took = []

    def end(self, name):
        now = time.monotonic()
        self.took.append((name, now - self.last))
        self.last = now

    def seconds(self):
        return self.last - self.began

    def line(self):
        return 'careless: %.0f s: %s' % (self.seconds(), ', '.join(
            '%s %.1f' % part for part in self.took))


def in_time(jobs, at_a_time, seconds, parts):
    """Each job with what in_turn() returned of it, as they end, so that a slow one hides nothing;
    after `seconds`, unless that is None, the rest is ended, and each stands as not tried."""
    latest = seconds and time.monotonic() + seconds
    waiting, running = list(jobs), {}
    # Those that are ended take no directory of theirs away.
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as whole:
        try:
            while waiting or running:
                while waiting and len(running) < at_a_time:
                    job, (here, there) = waiting.pop(0), FORK.Pipe(False)
                    process = FORK.Process(target=answer, args=(job, there, whole))
                    process.start()
                    there.close()
                    running[here] = job, process
                ended = connection.wait(list(running), latest and max(
                    0, latest - time.monotonic()))
                if not ended:
                    break
                for one in ended:
                    job, process = running.pop(one)
                    got = one.recv()  # EOFError: somebody ended it
                    process.join()
                    if isinstance(got, Exception):
                        raise got
                    yield job, *got
        finally:
            parts.end('the examples')
            for _, process in running.values():
                process.kill()  # at once: Pool.terminate() has no bound
            for _, process in running.values():
                process.join()
    late = [job for job, _ in running.values()] + waiting
    # What these had begun is no fault of an example; one that is ended needs a moment for it.
    enough = time.monotonic() + 5
    while late and left_running(os.environ[MARK]) and time.monotonic() < enough:
        time.sleep(0.05)
    parts.end('ending the rest')
    for job in late:
        yield job, '', (None, [(job[0], NO_TIME)], set())


def list_untried(untried):
    """Prints all that was not tried, each with its reason."""
    if untried:
        print('not tried:')
    for what, why in untried:
        if why != SILENT:
            print('  %s: %s' % (what, re.sub(r'\s+', ' ', why)[:160]))
    if silent := sum(why == SILENT for _, why in untried):
        print('  %d command line(s), each %s' % (silent, SILENT))


def choose(options, known):
    """The names of the examples to try, and [(what is left out, why)]. A name that is no example
    but a component stands for the component's examples."""
    if options.names:
        chosen = []
        for name in options.names:
            its = [] if name in known else sorted(careless_examples.of_components(known, [name]))
            if its:
                print('careless: %s is a component: its %d example(s), %s' % (
                    name, len(its), ' '.join(its)))
            chosen += its or [name]
        return list(dict.fromkeys(chosen)), []
    if options.component:
        changed = careless_examples.changed_since(options.since) if options.since else None
        return sorted(careless_examples.of_components(
            known, options.component.split(','), changed)), []
    tested = frozenset().union(*(e.sources for e in known.values()))
    other = sorted(careless_examples.sources() - tested)
    why = 'no test runs these %d in %s' % (len(other), options.preset)
    return sorted(known), [(' '.join(pathlib.Path(p).stem for p in other), why)] if other else []


def main(argv):
    if argv[:1] == ['--stand-in']:
        return stand_in(argv[1], argv[2], argv[3:])
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n', maxsplit=1)[0])
    parser.add_argument('names', nargs='*', metavar='NAME', help='an example, or a component')
    parser.add_argument('--all', action='store_true', help='every example')
    parser.add_argument('--component', metavar='NAME[,NAME]', help='the examples of components')
    parser.add_argument('--since', metavar='REV', help='with --component: only those that differ')
    parser.add_argument('-p', '--preset', default='linux-gcc')
    parser.add_argument('-j', '--jobs', type=int, default=JOBS, help='examples at a time')
    parser.add_argument('--bad', action='store_true', help='print the bad lines only')
    parser.add_argument('--seconds', type=float, metavar='N',
                        help='begin nothing after so many, and name what was not tried')
    options = parser.parse_args(argv)
    if bool(options.names) + options.all + bool(options.component) != 1:
        parser.error('name an example, a --component, or --all')
    if options.since and not options.component:
        parser.error('--since goes with --component')
    parts = Parts()
    open_faults = careless_report.load_known()
    try:
        known, targets = careless_examples.of_preset(options.preset)
        names, untried = choose(options, known)
        parts.end('the choice')
        needs = list(dict.fromkeys(t for n in names if n in known for t in known[n].needs))
        careless_examples.build(options.preset, {
            t for n in names if n in known for t in known[n].targets}.union(
                *(targets[test] for test in needs)))
        parts.end('the build')
        failed = careless_examples.make_inputs(options.preset, needs)
        parts.end('their input')
    except careless_examples.Unready as why:
        print('careless: nothing was tried: %s' % why)
        return 2
    prefix = alone()
    if not prefix:
        print('careless: no namespaces here; the examples see the real network and the files')
    os.environ[MARK] = str(os.getpid())
    unknown = [n for n in names if n not in known]
    untried += [(n, 'no test %s_runs in %s, nor a component of that name with an example' % (
        n, options.preset)) for n in unknown]
    untried += [(n, '%s fails, which makes its input' % t) for n in names if n in known
                for t in known[n].needs if t in failed]
    bad, tried, silent, faults, repaired, wanted = 0, 0, 0, 0, [], unknown[:]
    jobs = [(n, known[n].command, known[n].where, prefix, open_faults.get(n, {}))
            for n in names if n in known]
    for job, text, (count, without_trial, still) in in_time(jobs, options.jobs, options.seconds,
                                                         parts):
        print(careless_report.only_bad(text) if options.bad else text, end='', flush=True)
        bad += count or 0
        tried += count is not None
        if count is None:
            if without_trial and all(why == SILENT for _, why in without_trial):
                silent += 1
            elif job[0] in options.names:
                wanted.append(job[0])
        untried += without_trial
        faults += len(still)
        if count is not None:
            repaired += ['%s: %s' % (job[0], t) for t in job[4] if t not in still]
    late = [n for n, why in untried if why == NO_TIME]
    if late:
        print('careless: not tried, no time was left after %g s: %s' % (
            options.seconds, ' '.join(late)))
    if not options.bad:
        list_untried([(n, why) for n, why in untried if why != NO_TIME])
    for line in repaired:
        print('careless: no longer bad, so take it out of careless_known.json: ' + escaped(line))
    left = left_running(os.environ[MARK])
    if left:
        print('careless: still running at the end, and ended now:', ' '.join(left))
    parts.end('the end')
    seconds = parts.seconds()
    if options.seconds and seconds > options.seconds + OVER:
        print(parts.line())
    nothing = '; %d take(s) no word and no input' % silent if silent else ''
    if tried:
        print('careless: %d bad%s; %d of %d example(s) tried%s, in %.0f s' % (
            bad, ', and %d known (careless_known.json)' % faults if faults else '',
            tried, len(names), nothing, seconds))
    else:  # "0 bad" was read as a pass
        print('careless: nothing was tried: %s, in %.0f s' % (
            'none of %d example(s), for the reasons above%s' % (len(names), nothing) if names else
            'no example was chosen', seconds))
    # A name that was asked for and could not be tried is no pass.
    return 1 if bad or left or repaired or wanted else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
