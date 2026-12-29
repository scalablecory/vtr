"""`check.py test -p A,B` with the presets side by side, two at a time, each in a process of its
own.

They share the machine as one preset has it: a `Room` has as many places as the build or the tests
may use processors (CMAKE_BUILD_PARALLEL_LEVEL, --jobs). A test takes one place, a build half of
them, or all when it is a big one that half would make long, and what must run alone (a test with a
RESOURCE_LOCK or a fixture, or labelled `quiet`: test_jobs.alone) takes them all: nothing of any
preset runs beside it, no build either. The places are locks of the kernel, so a process that dies
gives its own back. Who waits for places holds the door, so that those who come later cannot pass
one that needs them all.

Ended in whatever way, this process takes those of the presets with it: they get an interrupt, on
which the supervisor of each build and test (tools/mutate/contain.py) ends all that it started."""
import contextlib
import ctypes
import fcntl
import json
import os
import signal
import sys
import tempfile
import time

AT_A_TIME = 2  # presets: each has links that take much memory
ENOUGH = 4  # jobs with which a big build is not much slower beside another: warm.JOBS says why
SMALL = 3  # build steps for each job of half the room: a compile, an archive and a link follow on
LOOK = 0.02  # seconds until a place that came free is seen
END = 15  # seconds that a preset's process has to end its build and tests
PR_SET_PDEATHSIG = 1  # linux/prctl.h


class NoRoom:
    """One preset at a time: nothing to share."""
    shared = False

    @contextlib.contextmanager
    def one(self):
        yield

    alone = one

    @contextlib.contextmanager
    def build(self, _steps):
        yield


class Room:
    """`jobs` of a build and `tests` at a time, for all presets together."""
    shared = True

    def __init__(self, jobs, tests):
        self.jobs, self.places = jobs, max(jobs, tests)
        self.each = -(-self.places // tests)  # of a test: no more than `tests` have room
        # Files without a name: nothing is left of them, however this ends.
        self.files = [tempfile.TemporaryFile() for _ in range(self.places + 1)]

    def close(self):
        for f in self.files:
            f.close()

    def locked(self, i, how):
        """The file `i`, opened anew and locked, or None when `how` does not wait for it: a lock
        belongs to an opening, so threads exclude each other as processes do."""
        fd = os.open('/proc/self/fd/%d' % self.files[i].fileno(), os.O_RDWR | os.O_CLOEXEC)
        try:
            fcntl.flock(fd, how)
        except BlockingIOError:
            os.close(fd)
            return None
        except BaseException:
            os.close(fd)
            raise
        return fd

    @contextlib.contextmanager
    def take(self, count):
        held = []
        try:
            door = self.locked(self.places, fcntl.LOCK_EX)
            try:
                while len(held) < count:
                    for i in range(self.places):
                        fd = self.locked(i, fcntl.LOCK_EX | fcntl.LOCK_NB)
                        if fd is not None:
                            held.append(fd)
                            if len(held) == count:
                                break
                    else:
                        time.sleep(LOOK)
            finally:
                os.close(door)
            yield
        finally:
            for fd in held:
                os.close(fd)

    def one(self):
        return self.take(self.each)

    def alone(self):
        return self.take(self.places)

    def share(self, steps):
        """The jobs of a build of `steps` steps (a text when nobody knows how many)."""
        half = max(1, self.jobs // AT_A_TIME)
        small = isinstance(steps, int) and steps <= SMALL * half
        return half if half >= ENOUGH or small else self.jobs

    @contextlib.contextmanager
    def build(self, steps):
        jobs, name = self.share(steps), 'CMAKE_BUILD_PARALLEL_LEVEL'
        before = os.environ.get(name)
        with self.take(jobs):
            os.environ[name] = str(jobs)
            try:
                yield
            finally:
                if before is None:
                    del os.environ[name]
                else:
                    os.environ[name] = before


room = NoRoom()  # in a preset's process the Room of all of them


def side_by_side(args, presets):
    """Whether these presets run beside each other: not where a run is timed (--repeat), nor for a
    plan, whose dry runs take no time."""
    return len(presets) > 1 and sys.platform == 'linux' and not getattr(args, 'repeat', None) \
        and not getattr(args, 'plan', False)


def child(one, preset, shared, parent, said, answer):
    """In the process of `preset`: `one(preset)`, its output to the file `said` and what it gives,
    as JSON, to `answer`."""
    global room
    status = 1
    try:
        signal.signal(signal.SIGINT, signal.default_int_handler)  # a shell's `&` ignores it
        ctypes.CDLL(None).prctl(PR_SET_PDEATHSIG, signal.SIGINT)
        if os.getppid() != parent:
            return
        os.dup2(said.fileno(), 1)
        sys.stdout = open(1, 'w', 1, encoding='utf-8', errors='replace', closefd=False)
        room = shared
        gave = one(preset)
        sys.stdout.flush()
        answer.write(json.dumps(gave).encode())
        answer.flush()
        status = 0
    except KeyboardInterrupt:
        status = 130
    except BaseException:  # noqa: B902  whatever it is, this process ends here
        import traceback
        traceback.print_exc()
    finally:
        with contextlib.suppress(BaseException):
            sys.stdout.flush()
        os._exit(status)


class Preset:
    """The process of one preset."""

    def __init__(self, one, preset, shared):
        self.preset, self.status = preset, None
        self.said, self.answer = tempfile.TemporaryFile(), tempfile.TemporaryFile()
        sys.stdout.flush()
        sys.stderr.flush()
        parent = os.getpid()
        self.pid = os.fork()
        if not self.pid:
            child(one, preset, shared, parent, self.said, self.answer)

    def ended(self):
        if self.status is None:
            pid, status = os.waitpid(self.pid, os.WNOHANG)
            if pid:
                self.status = os.waitstatus_to_exitcode(status)
        return self.status is not None

    def gave(self):
        """(what it printed, what `one` gave or None when it died before)."""
        for f in (self.said, self.answer):
            f.seek(0)
        said, answer = self.said.read().decode(errors='replace'), self.answer.read()
        return said, json.loads(answer) if answer and self.status == 0 else None


def end(running):
    """Ends the processes of these presets, with their builds and tests."""
    for p in running:
        if not p.ended():
            os.kill(p.pid, signal.SIGINT)
    until = time.monotonic() + END
    while not all([p.ended() for p in running]) and time.monotonic() < until:
        time.sleep(LOOK)
    for p in running:
        if not p.ended():
            os.kill(p.pid, signal.SIGKILL)
            os.waitpid(p.pid, 0)


def run_all(presets, one, jobs, tests):
    """Yields (preset, what it printed, what `one(preset)` gave there or None when its process died,
    its exit status) in the order of `presets`, each as soon as those before it have come."""
    shared, waiting, running, told = Room(jobs, tests), list(presets), [], 0
    try:
        while told < len(presets):
            while waiting and sum(not p.ended() for p in running) < AT_A_TIME:
                running.append(Preset(one, waiting.pop(0), shared))
            if running[told].ended():
                p = running[told]
                told += 1
                yield p.preset, *p.gave(), p.status
            else:
                time.sleep(LOOK)
    finally:
        end(running)
        for held in [shared, *(f for p in running for f in (p.said, p.answer))]:
            held.close()
