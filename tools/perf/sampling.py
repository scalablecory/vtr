"""Which functions a running Linux program spends its processor time in, with nothing installed.

The kernel looks at each thread once for every millisecond that it computed, and notes where it
was (perf_event_open, software clock). It lets anybody watch their own programs, also in WSL,
where there are no hardware counters. With perf_event_paranoid at 2, as usual, it tells nothing of
its own functions: then its share is one line, from the times that it keeps itself. An inlined
function counts for the one that holds it.

watch() is all that a caller needs. benchmarks/suite/suite_trace.py is the user.
"""
import bisect
import collections
import contextlib
import ctypes
import mmap
import os
import re
import shutil
import struct
import subprocess
import time

NUMBERS = {'x86_64': 298, 'aarch64': 241}  # of the system call
SOFTWARE, TASK_CLOCK = 1, 1
IP, TID = 1, 2  # what a sample has
NO_KERNEL, NO_HYPERVISOR = 1 << 5, 1 << 6
SAMPLE, LOST = 9, 2  # kinds of records
PERIOD = 1_000_000  # nanoseconds of a thread's processor time
PAGES = 32  # of a thread's ring, a power of two: more than a second of samples
LOOK = 0.2  # seconds between two looks at the rings
HEAD, TAIL = 1024, 1032  # in the ring's first page
KERNEL = '[the kernel]'
DEMANGLER = 'llvm-cxxfilt-20'


class CannotWatch(Exception):
    """The text is for a person."""


def opened(kind, config, tid, period=0, has=0, flags=0):
    """A file for one event of one thread, without what the kernel does for it. `has` is what a
    sample has."""
    # struct perf_event_attr up to its field `config2`: type, size, config, period, what a sample
    # has, no format, flags, no wake-up for each record: nobody waits for one, and each is an
    # interrupt.
    about = struct.pack('=IIQQQQQII', kind, 72, config, period, has, 0,
                        NO_KERNEL | NO_HYPERVISOR | flags, 0, 0).ljust(72, b'\0')
    call = ctypes.CDLL(None, use_errno=True).syscall
    call.restype = ctypes.c_long
    file = call(NUMBERS[os.uname().machine], about, tid, -1, -1, 1 << 3)
    if file < 0:
        raise OSError(ctypes.get_errno(), os.strerror(ctypes.get_errno()))
    return file


class Ring:
    """What the kernel writes of an event. It closes the event's file too."""

    def __init__(self, file, pages):
        self.file = file
        try:
            self.ring = mmap.mmap(file, (1 + pages) * mmap.PAGESIZE)
        except OSError:
            os.close(file)
            raise

    def raw(self):
        """The records since the last look."""
        head, = struct.unpack_from('=Q', self.ring, HEAD)
        tail, = struct.unpack_from('=Q', self.ring, TAIL)
        whole = self.ring[mmap.PAGESIZE:]
        start = tail % len(whole)
        data = (whole[start:] + whole[:start])[:head - tail]
        struct.pack_into('=Q', self.ring, TAIL, head)
        return data

    def close(self):
        self.ring.close()
        os.close(self.file)


class Thread(Ring):
    """One thread's samples."""

    def __init__(self, tid):
        super().__init__(opened(SOFTWARE, TASK_CLOCK, tid, PERIOD, IP | TID), PAGES)

    def take(self):
        """[address, ...] of the samples since the last look, and how many the ring lost."""
        return parsed(self.raw())


def parsed(data):
    """The addresses of the samples in a piece of a ring, and how many records were lost."""
    found, lost, at = [], 0, 0
    while at + 8 <= len(data):
        kind, _, size = struct.unpack_from('=IHH', data, at)
        if kind == SAMPLE:
            found.append(struct.unpack_from('=Q', data, at + 8)[0])
        elif kind == LOST:
            lost += struct.unpack_from('=Q', data, at + 16)[0]
        at += max(size, 8)
    return found, lost


class Mapped:
    """A file that the program runs from, with the names of its functions by address."""

    def __init__(self, path, name):
        self.name = name
        said = subprocess.run(['readelf', '-lW', path], capture_output=True, text=True, check=False)
        # Offset in the file, address, size in the file, of each part that is loaded.
        self.parts = [tuple(int(n, 16) for n in found) for found in re.findall(
            r'^\s+LOAD\s+(0x\w+) (0x\w+) 0x\w+ (0x\w+)', said.stdout, re.M)]
        names = {}
        for options in (['-D'], []):  # a library that was stripped has the first alone
            said = subprocess.run(['nm', '-CS', '--defined-only', *options, path],
                                  capture_output=True, text=True, errors='replace', check=False)
            for begin, size, function in re.findall(
                    r'^(\w+) (?:(\w+) )?[tTwWiu] (.*)$', said.stdout, re.M):
                # One of the assembler may say no size: it ends where the next begins.
                names[int(begin, 16)] = int(size or '0', 16), function
        self.starts = sorted(names)
        self.names = [names[start] for start in self.starts]

    @staticmethod
    def demangled(function):
        """Of a name that nm cannot read, as those of newer C++; without LLVM it stays."""
        if not function.startswith('_Z') or not shutil.which(DEMANGLER):
            return function
        return subprocess.run([DEMANGLER, function], capture_output=True, text=True,
                              check=False).stdout.strip() or function

    def function(self, offset):
        for begin, address, size in self.parts:
            if begin <= offset < begin + size:
                return self.at(address + offset - begin)
        return ''

    def at(self, address):
        """Empty for one between two functions: a stripped library names only what it exports."""
        place = bisect.bisect_right(self.starts, address) - 1
        if place < 0:
            return ''
        size, function = self.names[place]
        there = not size or address < self.starts[place] + size
        return self.demangled(function) if there else ''


def maps_of(pid):
    """[(from, to, offset, path)] of the memory that the program may run."""
    with open('/proc/%d/maps' % pid, encoding='utf-8') as f:
        lines = [line.rstrip('\n').split(None, 5) for line in f]
    found = []
    for area, rights, offset, _, _, *path in lines:
        if 'x' in rights:
            begin, end = (int(n, 16) for n in area.split('-'))
            found.append((begin, end, int(offset, 16), path[0] if path else ''))
    return found


def written_names(pid):
    """What a runtime that compiles while it runs says of its functions, in the file that perf
    reads too: [(from, to, name)]. .NET writes it with DOTNET_PerfMapEnabled=1."""
    found = []
    with contextlib.suppress(OSError), open('/tmp/perf-%d.map' % pid, encoding='utf-8',
                                            errors='replace') as f:
        for line in f:
            begin, size, name = line.rstrip('\n').split(' ', 2)
            found.append((int(begin, 16), int(begin, 16) + int(size, 16), name))
    return sorted(found)


def named(counts, areas, written, root=''):
    """{(function, module): samples} of {address: samples}. The files are read below `root`."""
    files, found = {}, collections.Counter()
    starts = [begin for begin, _, _ in written]
    for address, count in counts.items():
        place = bisect.bisect_right(starts, address) - 1
        if place >= 0 and address < written[place][1]:
            found[written[place][2], 'compiled while it ran'] += count
            continue
        area = next((each for each in areas if each[0] <= address < each[1]), None)
        path = area[3] if area else ''
        module = os.path.basename(path) or 'no file'
        function = ''
        if path.startswith('/'):
            if path not in files:
                files[path] = Mapped(root + path, module)
            function = files[path].function(address - area[0] + area[2])
        found[function or '[no name in %s]' % module, module] += count
    return found


def computed(pid):
    """Seconds of its processor time in its own code and in the kernel."""
    with open('/proc/%d/stat' % pid, encoding='ascii', errors='replace') as f:
        fields = f.read().rpartition(')')[2].split()
    return tuple(int(fields[n]) / os.sysconf('SC_CLK_TCK') for n in (11, 12))


def threads_of(pid):
    try:
        return {int(name) for name in os.listdir('/proc/%d/task' % pid)}
    except FileNotFoundError:
        raise CannotWatch('the program ended while it was watched') from None


def look_for(pid, seconds):
    """({address: samples}, lost) of all its threads, those that begin meanwhile too."""
    counts, lost, watched, gone = collections.Counter(), 0, {}, set()
    end = time.monotonic() + seconds
    try:
        while True:
            for tid in threads_of(pid) - set(watched) - gone:
                try:
                    watched[tid] = Thread(tid)
                except ProcessLookupError:
                    gone.add(tid)
                except OSError as why:
                    raise CannotWatch(
                        'the kernel lets nobody watch it: %s. A number over 2 in '
                        '/proc/sys/kernel/perf_event_paranoid does that' % why) from None
            for thread in watched.values():
                found, missed = thread.take()
                counts.update(found)
                lost += missed
            left = end - time.monotonic()
            if left <= 0:
                return counts, lost
            time.sleep(min(LOOK, left))
    finally:
        for thread in watched.values():
            thread.close()


def watch(pid, seconds, over=lambda: None):
    """({'seconds': of processor time, 'lost': samples}, [(function, seconds, module)] with the
    longest first) of a running program of this user. `over` is called when nothing more is
    collected."""
    before = computed(pid)
    counts, lost = look_for(pid, seconds)
    over()
    own, kernel = (now - then for now, then in zip(computed(pid), before))
    if not counts:
        raise CannotWatch('it did not compute while it was watched')
    # The samples are of its own code alone: what the kernel did for it gives none.
    whole = sum(counts.values())
    found = named(counts, maps_of(pid), written_names(pid), '/proc/%d/root' % pid)
    functions = [(function, own * count / whole, module)
                 for (function, module), count in found.items()]
    functions.append((KERNEL, kernel, KERNEL))
    return ({'seconds': own + kernel, 'lost': lost, 'samples': whole},
            sorted(functions, key=lambda each: -each[1]))
