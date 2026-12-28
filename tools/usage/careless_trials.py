"""The careless runs of tools/usage/careless.py: which there are for a command line, one run in a
directory that goes away, and what is said of it.

A command line is a dictionary: `program`, `words`, `files` (the directory with what was there
before it), `inputs` and `outputs` (words that are files), `changes` (inputs that it keeps),
`stdin` (the name of the file that it reads there, or None) and `piped` (through a pipe)."""
import contextlib
import ctypes
import fcntl
import os
import pathlib
import re
import resource
import shutil
import signal
import struct
import subprocess
import tempfile
import termios
import threading
import time
import typing
import zlib

LIMIT = 5  # seconds for a run; an example that serves until it is stopped takes them all
WRITTEN = 256 << 20  # bytes that a run may write into one file, what it says included
SAID = 1 << 20  # bytes of what it says that are kept, the last ones
OWN = 4  # files of its own that are tried for one command line
PAUSE = 0.05  # seconds between two pieces in a pipe, after the first was taken
CLOCK = 1.1  # seconds after which an output with the time in it is another one
ELSEWHERE = 'elsewhere/'
MARK = 'VTR_CARELESS'  # in the environment of every process that a run starts
PR_SET_PDEATHSIG = 1  # linux/prctl.h
IN_ACCESS, IN_MODIFY, IN_OPEN, IN_MOVED_TO, IN_CREATE = 1, 2, 0x20, 0x80, 0x100  # linux/inotify.h
IN_ISDIR, IN_NONBLOCK, IN_CLOEXEC = 0x40000000, 0o4000, 0o2000000
STRANGER = b'somebody else made this\n'

# In a mount namespace: all that can be written becomes read-only, but for one directory.
CAGE = '''keep=$1 where=$2; shift 2
ip link set lo up 2>&-  # an example that is server and client in one
mount --bind "$keep" "$keep" || exit 125
while read -r _ at type how _; do
  case $type in proc|sysfs|cgroup*|dev*|binfmt_misc|configfs) continue;; esac
  case $how in rw,*) [ "$at" = "$keep" ] || mount -o remount,bind,ro "$at" 2>&-;; esac
done < /proc/self/mounts
cd "$where" && "$@"
'''


class Trial(typing.NamedTuple):
    """One careless run."""
    what: str
    kind: str
    words: list
    stdin: str | None = None
    change: typing.Callable | None = None  # what is done to the files before it
    full: bool = False  # standard output is /dev/full
    limit: int = 0  # bytes that a file may have
    first: 'Trial | None' = None  # a run before it, in the same directory
    pieces: bool = False  # standard input comes in two pieces
    own: str | None = None  # the file of its own that is watched
    rewrites: bool = False  # which it writes anew each time


class Result(typing.NamedTuple):
    """What a run did."""
    status: int | None  # below 0 for a signal; None for a run without an end
    changed: list  # inputs, old outputs and others' files that are not as they were
    said: str  # both outputs, without lines that say nothing
    out: bytes  # standard output alone
    files: dict  # each file that is new or changed: (its bytes, their sum)
    read: set  # names in its directory that it read before it wrote them, if it did
    passing: set  # names that it made and took away again
    holds: dict  # the files that it was asked for, as they are after it


class Good(typing.NamedTuple):
    """What the command line does as it is in its test."""
    out: bytes
    files: dict
    read: set
    passing: set
    after: pathlib.Path  # the files after it
    steady: bool  # it says the same each time
    steady_files: bool  # and writes the same


def content(path):
    """What a path holds, to compare with later: None when it is gone."""
    if path.is_dir():
        return 'a directory'
    return path.read_bytes() if path.exists() else None


def digest(path):
    """(the bytes of a file, their sum)."""
    data = path.read_bytes()
    return len(data), zlib.crc32(data)


def stamps(root):
    """{name: what changes when a file is written} of a directory and those in it."""
    found = {}
    for path in root.rglob('*'):
        if path.is_file():
            stat = path.stat()
            found[str(path.relative_to(root))] = stat.st_mtime_ns, stat.st_size, stat.st_ino
    return found


def alone():
    """The words before a command that leave it one directory to write in, no network but its
    own, and nothing of it behind; or none where the system does not allow that."""
    words = ['unshare', '--map-root-user', '--net', '--ipc', '--mount', '--pid', '--fork',
             '--kill-child', '--mount-proc', 'sh', '-c', CAGE, 'sh']
    if not shutil.which('unshare'):
        return []
    with tempfile.TemporaryDirectory() as root:
        tried = subprocess.run([*words, root, root, 'touch', 'it'], check=False,
                               stderr=subprocess.DEVNULL)
        return words if tried.returncode == 0 and os.path.exists(root + '/it') else []


def end(process):
    """Ends what a command started and left behind, and then the command."""
    try:
        os.killpg(process.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    process.wait()


def left_running(mark):
    """Ends every process that a run of this tool started and that still runs: [its name]."""
    found = []
    for path in pathlib.Path('/proc').glob('[0-9]*'):
        try:
            if ('%s=%s' % (MARK, mark)).encode() in (path / 'environ').read_bytes().split(b'\0'):
                found.append((path / 'comm').read_text().strip())
                os.kill(int(path.name), signal.SIGKILL)
        except (OSError, ValueError):  # it ended, or it is somebody else's
            pass
    return found


class Watch:
    """What happens to the names in one directory."""

    def __init__(self, root):
        self.libc = ctypes.CDLL(None)
        self.fd = self.libc.inotify_init1(IN_NONBLOCK | IN_CLOEXEC)
        self.libc.inotify_add_watch(self.fd, os.fsencode(root), IN_ACCESS | IN_MODIFY |
                                    IN_MOVED_TO | IN_CREATE | IN_OPEN)

    def close(self):
        """({names read, and not written before}, {names written or made})."""
        opened, read, written = set(), set(), set()
        while True:
            try:
                data = os.read(self.fd, 1 << 16)
            except BlockingIOError:
                break
            while data:
                _, what, _, size = struct.unpack_from('iIII', data)
                name = os.fsdecode(data[16:16 + size].rstrip(b'\0'))
                data = data[16 + size:]
                if not name or what & IN_ISDIR:
                    continue
                if what & IN_OPEN:
                    opened.add(name)
                elif what & IN_ACCESS:
                    if name not in written:
                        read.add(name)
                else:
                    written.add(name)
        os.close(self.fd)
        return read | (opened - written), written  # a file that is mapped tells of no read


def feed(pipe, text, pieces):
    """Writes standard input into a pipe; in two pieces when that is asked for, the second after
    somebody took the first."""
    half = len(text) // 2 if pieces else 0
    try:
        pipe.write(text[:half])
        pipe.flush()
        latest = time.monotonic() + LIMIT / 2
        waiting = bytearray(4)
        while half and time.monotonic() < latest:
            fcntl.ioctl(pipe, termios.FIONREAD, waiting)
            if not any(waiting):
                time.sleep(PAUSE)
                break
            time.sleep(PAUSE / 10)
        pipe.write(text[half:])
        pipe.flush()
    except OSError:  # it reads no more
        pass
    with contextlib.suppress(OSError):
        pipe.close()


def listen(pipe, said):
    """Keeps the end of what comes from a pipe."""
    while part := pipe.read1(1 << 16):
        said.append(part)
        while len(said) > 1 and sum(map(len, said)) - len(said[0]) > SAID:
            said.pop(0)
    pipe.close()


def signaled(status, err):
    """(status, standard error) of a command that a shell ran: a status above 128 is a signal
    when the shell says so in its last line, "Aborted", which goes."""
    lines = err.rstrip().split(b'\n')
    with contextlib.suppress(ValueError):
        if signal.strsignal(status - 128).encode() in lines[-1]:
            return 128 - status, b'\n'.join(lines[:-1])
    return status, err


def start(line, trial, prefix, directory):
    """Runs the command once in `directory`/files; (status, standard output, both)."""
    root = directory / 'files'

    def bounds():
        ctypes.CDLL(None).prctl(PR_SET_PDEATHSIG, signal.SIGKILL)
        # No program is told of a crash: a limit of 1 skips the one in `core_pattern`, a limit of 0
        # does not, and WSL's held a dying process for seconds.
        resource.setrlimit(resource.RLIMIT_CORE, (1, 1))
        size = trial.limit or WRITTEN
        resource.setrlimit(resource.RLIMIT_FSIZE, (size, size))
        if trial.limit:  # as a full disk: the write fails, and nobody is killed
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)

    through = trial.stdin and (line.get('piped') or trial.pieces)
    # The shell opens a directory for standard input too; reading it then fails.
    fd = os.open(root / trial.stdin if trial.stdin and not through else os.devnull, os.O_RDONLY)
    text = (root / trial.stdin).read_bytes() if through else b''
    cage = [*prefix, str(directory), str(root)] if prefix else []
    with open('/dev/full' if trial.full else directory / 'out', 'wb') as out, \
            open(directory / 'err', 'wb') as err:
        # A limit holds for a captured output as well, so there it is a pipe.
        sink = (subprocess.PIPE, subprocess.PIPE) if trial.limit else (out, err)
        process = subprocess.Popen(
            [*cage, line['program'], *trial.words], cwd=root,
            stdin=subprocess.PIPE if through else fd, stdout=sink[0], stderr=sink[1],
            start_new_session=True, preexec_fn=bounds,
            env={**os.environ, 'HOME': str(directory / 'home'),
                 'TMPDIR': str(directory / 'home')})
    os.close(fd)
    heard = [], []
    threads = [threading.Thread(target=listen, args=a, daemon=True) for a in
               ((process.stdout, heard[0]), (process.stderr, heard[1])) if a[0]]
    if through:
        threads.append(threading.Thread(target=feed, args=(process.stdin, text, trial.pieces),
                                        daemon=True))
    for thread in threads:
        thread.start()
    try:
        status = process.wait(timeout=LIMIT)
    except subprocess.TimeoutExpired:
        status = None
    end(process)
    for thread in threads:  # without a cage, what it left behind can hold a pipe
        thread.join(timeout=1)
    out, err = [b''.join(h) for h in heard] if trial.limit else [
        b'' if trial.full and n == 'out' else tail(directory / n) for n in ('out', 'err')]
    if prefix and status and status > 128:
        status, err = signaled(status, err)
    return status, out, err


def tail(path):
    """The last bytes of a file, however long it is."""
    with open(path, 'rb') as file:
        file.seek(max(0, file.seek(0, os.SEEK_END) - SAID))
        return file.read()


def run(line, trial, prefix, keep=None, names=()):
    """Runs one trial. `keep` is a directory to be made with the files as they are after it, and
    `names` are the files that the result `holds`, wherever the trial put them."""
    with tempfile.TemporaryDirectory() as name:
        directory = pathlib.Path(name)
        root = directory / 'files'
        shutil.copytree(line['files'], root, symlinks=True)
        (directory / 'home').mkdir()
        if trial.first:
            if trial.first.change:
                trial.first.change(root)
            start(line, trial.first, prefix, directory)
        old = stamps(root)
        if trial.change:
            trial.change(root)
        strangers = [n for n in stamps(root) if n not in old and trial.kind not in
                     ('path', 'same')]
        kept = [n for n in line['inputs'] + line['outputs'] + [trial.own]
                if n and (root / n).exists()]
        before = {n: content(root / n) for n in dict.fromkeys(kept + strangers)}
        old = stamps(root)
        watch = Watch(root)
        status, out, err = start(line, trial, prefix, directory)
        read, written = watch.close()
        new = stamps(root)
        if keep:
            shutil.copytree(root, keep, symlinks=True)
        changed = [n for n in before if content(root / n) != before[n]]
        files = {n: digest(root / n) for n, s in new.items() if old.get(n) != s}
        holds = {}
        for n in names:
            places = [ELSEWHERE + n, n]
            if n in line['inputs'] + line['outputs']:  # nowhere but where it was asked for
                places = places[:1] if (root / ELSEWHERE).is_dir() else [n]
            there = [root / p for p in places if (root / p).is_file()]
            if there:
                holds[n] = digest(there[0])
    said = '\n'.join(s for s in (out + b'\n' + err).decode('utf-8', 'replace').splitlines()
                     if any(c.isalnum() for c in s))
    return Result(status, changed, said, out, files, read,
                  {n for n in written if n not in new and n not in old}, holds)


def shorter(name, part):
    """A change that leaves only the first part of a file."""
    def change(root):
        whole = (root / name).read_bytes()
        (root / name).write_bytes(whole[:int(len(whole) * part)])
    return change


def folder(name):
    """A change that puts a directory in a file's place."""
    def change(root):
        (root / name).unlink()
        (root / name).mkdir()
    return change


def instead(line, old, new):
    """The words with another path for one of the files."""
    return [new if w == old or os.path.normpath(w) == old else w for w in line['words']]


def file_trials(line, good):
    """Careless runs with the files that are named on the command line, or are standard input."""
    words, files, stdin = line['words'], line['inputs'], line['stdin']

    def nothing(root):  # a name that the example takes by default is not there either
        shutil.rmtree(root)
        root.mkdir()

    if files:
        yield Trial('no name', 'none', [], None, nothing)
    for name in files + ([stdin] if stdin else []):
        # Programs that read lines take a directory on standard input for an empty file.
        if name in files or not line.get('piped'):
            yield Trial('a directory for ' + name, 'directory' if name in files else 'empty',
                        words, stdin, folder(name))
        yield Trial('an empty ' + name, 'empty', words, stdin, shorter(name, 0))
        yield Trial('half of ' + name, 'half', words, stdin, shorter(name, 0.5))
        if name in files:
            yield Trial('no file ' + name, 'missing', instead(line, name, 'no-such-file'), stdin)
    for output in line['outputs']:
        yield Trial('no folder for ' + output, 'missing',
                    instead(line, output, 'no-such-folder/' + os.path.basename(output)), stdin)
        for name in files:
            yield Trial('both are ' + name, 'same', instead(line, output, name), stdin)
            yield Trial('and as ./' + name, 'same', instead(line, output, './' + name), stdin)
            yield Trial('and by a link', 'same', instead(line, output, 'another-name'), stdin,
                        lambda root, name=name: (root / 'another-name').symlink_to(root / name))
    named = files + line['outputs']
    if named:
        def elsewhere(root):  # with to.txt goes to.txt.key, which it finds by that name
            for name in named + [n for n in good.read if n.startswith(tuple(named)) and
                                 n not in named]:
                (root / ELSEWHERE / name).parent.mkdir(parents=True, exist_ok=True)
                if (root / name).exists():
                    (root / name).rename(root / ELSEWHERE / name)

        def spelled(before):
            return [before + w if os.path.normpath(w) in named else w for w in words]

        yield Trial('all by ./', 'path', spelled('./'), stdin)
        if stdin not in named:
            yield Trial('all in another folder', 'path', spelled(ELSEWHERE), stdin, elsewhere)


def word_trials(line):
    """Careless runs with words that are no files."""
    words, stdin = line['words'], line['stdin']
    if words:
        yield Trial('a word too many', 'extra', [*words, 'one-too-many'], stdin)
    for i, word in enumerate(words):
        if os.path.normpath(word) in line['inputs'] + line['outputs'] or not word:
            continue
        wrong = [''] if not word.startswith('-') else []
        if re.fullmatch(r'-?\d+(\.\d+)?', word):
            wrong += [word + ',5', word + 'x']
        elif word[-1].isdigit():
            wrong.append(word + 'x')
        for new in wrong:
            yield Trial('"%s" for %s' % (new, word), 'number' if new else 'word',
                        [*words[:i], new, *words[i + 1:]], stdin)


def pipe_trials(line, good):
    """Careless runs with what comes on standard input."""
    name = line['stdin']
    if not name:
        return
    text = (line['files'] / name).read_bytes()

    def becomes(new):
        return lambda root: (root / name).write_bytes(new)

    if text.endswith(b'\n'):
        yield Trial('no last line end', 'tail', line['words'], name,
                    becomes(text[:-2 if text.endswith(b'\r\n') else -1]))
    yield Trial('a line of 5000 characters', 'half', line['words'], name,
                becomes(text + b'x' * 5000 + b'\n'))
    if good.steady and good.steady_files and len(text) > 1:
        yield Trial('in two pieces', 'pieces', line['words'], name, None, pieces=True)


def output_trials(line, good, prefix):
    """Runs that cannot write, and runs that come again."""
    words, stdin = line['words'], line['stdin']
    if good.out and (words or stdin):  # one that takes nothing tells its story to a person
        yield Trial('output to /dev/full', 'lost', words, stdin, full=True)
    yield Trial('the same again', 'again', words, stdin, first=Trial('', '', words, stdin))
    # The output of an earlier run has its room on the disk already: without it, if that works. A
    # disk image that is written into and does not grow stays.
    old = [n for n in line['outputs'] if (line['files'] / n).exists()]

    def no_old(root):
        for name in old:
            (root / name).unlink()

    change, files = None, good.files
    if old:
        result = run(line, Trial('', '', words, stdin, no_old), prefix)
        if result.status == 0:
            change, files = no_old, result.files
    largest = max((f[0] for n, f in files.items() if (change and n in old) or
                   not (line['files'] / n).exists() or
                   (line['files'] / n).stat().st_size < f[0]), default=0)
    if largest > 1:
        full = Trial('a full disk', 'limit', words, stdin, change, limit=largest // 2)
        yield full
        yield Trial('again after a full disk', 'after', words, stdin, first=full)


def own_trials(line, good, prefix):
    """Careless runs with files that the example finds or makes without being told."""
    words, stdin = line['words'], line['stdin']
    named = {*line['inputs'], *line['outputs'], stdin}

    def there(name, source, then=None):
        def change(root):
            shutil.copy(source, root / name)
            if then:
                then(root)
        return change

    def stranger(name):
        return lambda root: (root / name).write_bytes(STRANGER)

    found = [(n, line['files'] / n, n in good.files) for n in sorted(good.read - named)
             if (line['files'] / n).is_file()]
    for name in sorted(set(good.files) - named)[:OWN]:
        if (line['files'] / name).exists():
            continue
        again = run(line, Trial('', '', words, stdin, there(name, good.after / name)), prefix)
        if name in again.read:
            found.append((name, good.after / name, name in again.files))
        else:
            yield Trial("another's " + name, 'made', words, stdin, stranger(name), own=name)
    passing = sorted(good.passing - named)[:OWN]
    if passing:  # a name with a drawn part is another one each time: nobody's file has it
        again = run(line, Trial('', '', words, stdin), prefix)
        passing = [name for name in passing if name in again.passing]
    for name in passing:
        yield Trial("another's " + name, 'passing', words, stdin, stranger(name), own=name)
        for old in line['inputs'][:1]:
            yield Trial('%s is %s' % (old, name), 'same', instead(line, old, name), stdin,
                        there(name, line['files'] / old), own=name)
    for name, source, rewrites in found[:OWN]:
        for what, kind, then in (('its %s empty', 'empty', shorter(name, 0)),
                                 ('half of its %s', 'half', shorter(name, 0.5)),
                                 ('a directory for its %s', 'directory', folder(name))):
            yield Trial(what % name, kind, words, stdin, there(name, source, then), own=name,
                        rewrites=rewrites)
        for old in line['inputs'][:1]:
            yield Trial('its %s for %s' % (name, old), 'own', instead(line, old, name), stdin,
                        there(name, source), own=name, rewrites=rewrites)


def trials(line, good, prefix):
    """Every careless run of a command line."""
    yield from file_trials(line, good)
    yield from word_trials(line)
    yield from pipe_trials(line, good)
    yield from output_trials(line, good, prefix)
    yield from own_trials(line, good, prefix)


def left(trial, result, good):
    """The files that a failure left behind which are none, or only a part, of what a good run
    leaves."""
    if result.status in (0, None) or trial.kind in ('path', 'again'):
        return []
    return sorted(n for n, (size, _) in result.files.items() if n != trial.own and
                  (n not in good.files or size < good.files[n][0]) and
                  (size > 0 or n in good.files))


def lost(trial, result, good):
    """What a run on a full disk did not write and said nothing of: files, or stdout."""
    if result.status != 0 or trial.kind not in ('lost', 'limit'):
        return []
    if trial.kind == 'lost':
        return ['stdout']
    return sorted(n for n in good.files if result.holds.get(n) != good.files[n])


def verdict(trial, result, good, line):
    """`bad`, `look` or `ok` for one run."""
    kind, status, said = trial.kind, result.status, result.said
    may_change = line['changes'] + line['outputs'] + ([trial.own] if trial.rewrites else [])
    by_design = set(result.changed) <= set(may_change)
    same_files = result.holds == good.files
    same = good.steady and result.out == good.out and (same_files or not good.steady_files)
    if status is None:  # a server, or a name that it asks the network for
        return 'look' if kind in ('none', 'extra', 'word') else 'bad'
    if status < 0 or 'Sanitizer: ' in said:
        return 'bad'
    # A report that each run writes anew, what an ended run left behind, or a loss.
    if kind in ('made', 'passing') and status == 0:
        return 'look' if result.changed else 'ok'
    if result.changed and not (by_design and (status == 0 or kind == 'lost')):
        return 'bad'
    if kind == 'limit' and (half := left(trial, result, good)):  # `take.wav.part` says what it is
        return 'look' if said and all(n.endswith('.part') for n in half) else 'bad'
    if status != 0:  # with an exception's own text, `std::bad_alloc`, nobody finds the file
        if not said or said.startswith('std::') or kind in ('path', 'pieces', 'after'):
            return 'bad'
        return 'look' if left(trial, result, good) else 'ok'
    if kind in ('path', 'again') and good.steady_files and not same_files:
        return 'bad' if kind == 'path' else 'look'  # a log grows with each run
    if kind in ('path', 'again', 'after') or (kind in ('tail', 'pieces') and same):
        return 'ok'
    if kind == 'lost':  # beside a file that it writes, the words are not what it is for
        return 'look' if good.files else 'bad'
    if kind == 'number' and not same:
        return 'look'
    # An output that takes the place of a link leaves the input as it was.
    return 'look' if kind in ('empty', 'half', 'tail', 'extra', 'word', 'own') or \
        trial.what == 'and by a link' else 'bad'
