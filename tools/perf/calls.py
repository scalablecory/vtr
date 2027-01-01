"""In which system calls a running Linux program spends its time in the kernel: how often each is
made, how long it computes and how long it waits. It stops the program nowhere.

The kernel has an event for the begin and the end of each system call, and lets anybody watch
those of their own programs (perf_event_open). But it tells the events' numbers only to who may
read /sys/kernel/tracing: where that is closed, somebody with the right writes them into a file
once for each kernel (HOW), and nobody guesses them.

  numbers()                   {(ENTER or EXIT, call): number}, or CannotName with how to get them
  watch(pid, seconds, known)  first the program without this, then counts of all KINDS, then the
                              times of the MATTER most frequent ones
  lines(found, rate)          the same as text, with what the watching cost

What this can't say: what happens inside a call, and which operations an io_uring_enter did.
Page faults and interrupts are no calls: they are in the rest. benchmarks/suite/suite_trace.py is
the user.
"""
import collections
import contextlib
import ctypes
import os
import re
import struct
import time

import kernel_side
import sampling

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EVENTS = '/sys/kernel/tracing/events/syscalls'
FILE = os.path.join(ROOT, 'build/syscall-events.txt')
HOW = ("sudo sh -c 'uname -rv; grep -H . %s/sys_*/id' > build/syscall-events.txt" % EVENTS)
ENTER, EXIT = 'enter', 'exit'
# What servers ask for while they serve. All calls that there are would take minutes to count.
KINDS = ('read', 'write', 'readv', 'writev', 'recvfrom', 'sendto', 'recvmsg', 'sendmsg',
         'recvmmsg', 'sendmmsg', 'accept4', 'connect', 'socket', 'shutdown', 'close',
         'setsockopt', 'getsockopt', 'epoll_wait', 'epoll_pwait', 'epoll_pwait2', 'epoll_ctl',
         'io_uring_enter', 'poll', 'ppoll', 'futex', 'sched_yield', 'nanosleep',
         'clock_nanosleep', 'madvise', 'mmap', 'munmap', 'mprotect', 'ioctl', 'membarrier',
         'getrandom')
MATTER = 10
# Each open event makes each switch of its thread dearer, by 0.1 us in a small trial.
MOST_EVENTS = 64
MOST_THREADS = 16
PLAIN = 5  # seconds without any event
PIECES = 5  # of PLAIN: how much they differ is what a cost can't be told from
COUNT = 1  # seconds for each group of kinds that are counted
CLOSING = 0.1  # seconds for each event of a call, at most, in a small trial
LOOK = 0.05  # seconds between two looks at the rings
TOO_DEAR = 0.1  # of the program's processor time
TRACEPOINT, DUMMY = 2, 9
TIME, IDENTIFIER = 1 << 2, 1 << 16
TIMES_ON_ALL, SWITCHES = 1 << 18, 1 << 26  # flags: of each record, and a record for each switch
SWITCH, SWITCHED_OUT = 14, 1 << 13  # a kind of record, and a bit in it
WRITE_INTO, NUMBER_OF = 0x2405, 0x80082407  # ioctl


class CannotName(Exception):
    """The text is for a person."""


def numbers(events=EVENTS, file=FILE):
    """Of the kernel that runs, as it says them itself, or as they were written into `file`."""
    found = {}
    with contextlib.suppress(OSError):
        for name in os.listdir(events):
            if not name.startswith('sys_'):  # a file beside the folders
                continue
            with open(os.path.join(events, name, 'id'), encoding='ascii') as f:
                found[name] = int(f.read())
    if not found:
        try:
            with open(file, encoding='utf-8') as f:
                kernel, *rest = f.read().splitlines() or ['']
        except OSError:
            raise CannotName('the numbers of its events are not for everybody. Who may, writes '
                             'them down once, in the folder of the repository: ' + HOW) from None
        its = os.uname()
        if kernel != '%s %s' % (its.release, its.version):
            raise CannotName('%s is of another kernel than runs now. Make it again: %s'
                             % (file, HOW))
        for line in rest:
            if each := re.fullmatch(r'.*/(sys_(?:enter|exit)_\w+)/id:(\d+)', line):
                found[each[1]] = int(each[2])
    known = {}
    for name, number in found.items():
        if each := re.fullmatch(r'sys_(enter|exit)_(\w+)', name):
            known[each[1], each[2]] = number
    if not any((ENTER, kind) in known and (EXIT, kind) in known for kind in KINDS):
        raise CannotName('%s has no number of a call. Make it again: %s' % (file, HOW))
    return known


def kernel_times(pid):
    """{thread: seconds in the kernel}"""
    found = {}
    for tid in sampling.threads_of(pid):
        with contextlib.suppress(FileNotFoundError, ProcessLookupError), open(
                '/proc/%d/task/%d/stat' % (pid, tid), encoding='ascii', errors='replace') as f:
            found[tid] = int(f.read().rpartition(')')[2].split()[12]) / os.sysconf('SC_CLK_TCK')
    return found


def busiest(then, later):
    """(threads, their part of the kernel's time): those that matter, the busiest first."""
    used = {tid: seconds - then.get(tid, 0) for tid, seconds in later.items()}
    whole, taken, part = sum(used.values()), [], 0
    for tid in sorted(used, key=lambda tid: -used[tid]):
        if taken and (len(taken) == MOST_THREADS or not used[tid] or part >= 0.99 * whole):
            break
        taken.append(tid)
        part += used[tid]
    return taken, part / whole if whole else 1


def groups(those, size):
    return [those[at:at + size] for at in range(0, len(those), size)]


def spent(data, names, into):
    """Adds to into[call] = [calls, nanoseconds computed, waited] what the records of one thread
    say. `names` has (ENTER or EXIT, call) by the event's identifier. Returns how many were lost."""
    at, lost, call, began, away, left = 0, 0, None, 0, 0, None
    while at + 8 <= len(data):
        kind, bits, size = struct.unpack_from('=IHH', data, at)
        if kind == sampling.SAMPLE:
            its, when = struct.unpack_from('=QQ', data, at + 8)
            side, name = names[its]
            if side == ENTER:
                call, began, away = name, when, 0
            elif call == name:
                into[name][0] += 1
                into[name][1] += when - began - away
                into[name][2] += away
                call = None
        elif kind == SWITCH:
            when, = struct.unpack_from('=Q', data, at + size - 16)
            if bits & SWITCHED_OUT:
                left = when
            elif left is not None:
                away += when - left
                left = None
        elif kind == sampling.LOST:
            lost += struct.unpack_from('=Q', data, at + 16)[0]
            call = left = None  # its end may be among them
        at += max(size, 8)
    return lost


def control(file, request, value):
    if ctypes.CDLL(None, use_errno=True).ioctl(file, ctypes.c_ulong(request), value):
        raise OSError(ctypes.get_errno(), os.strerror(ctypes.get_errno()))


class Timed:
    """The begins, ends and switches of one thread."""

    def __init__(self, tid, kinds, known, pages):
        self.files, self.names, self.data = [], {}, []
        self.ring = sampling.Ring(sampling.opened(
            sampling.SOFTWARE, DUMMY, tid, 0, TIME | IDENTIFIER, TIMES_ON_ALL | SWITCHES), pages)
        try:
            for name in ((side, kind) for kind in kinds for side in (ENTER, EXIT)):
                self.files.append(sampling.opened(TRACEPOINT, known[name], tid, 1,
                                                  TIME | IDENTIFIER))
                its = ctypes.c_uint64()
                control(self.files[-1], NUMBER_OF, ctypes.byref(its))
                self.names[its.value] = name
                control(self.files[-1], WRITE_INTO, self.ring.file)
        except BaseException:
            self.close()
            raise

    def look(self):
        self.data.append(self.ring.raw())

    def close(self):
        for file in self.files:
            os.close(file)
        self.ring.close()


class Counted:
    """How often one thread began each kind of call."""

    def __init__(self, tid, kinds, known, _):
        self.files = {}
        try:
            for kind in kinds:
                self.files[kind] = sampling.opened(TRACEPOINT, known[ENTER, kind], tid)
        except BaseException:
            self.close()
            raise

    def look(self):
        pass

    def counts(self):
        return {kind: struct.unpack('=Q', os.read(file, 8))[0] for kind, file in self.files.items()}

    def close(self):
        for file in self.files.values():
            os.close(file)


def during(pid, seconds, threads, kinds, known, what):
    """What the system counted of the program in that time, and a `what` of each thread."""
    watched = []
    try:
        for tid in threads:
            with contextlib.suppress(ProcessLookupError):  # it ended
                watched.append(what(tid, kinds, known, 256 if len(threads) <= 4 else 64))
        then, end = kernel_side.now(pid), time.monotonic() + seconds
        while (left := end - time.monotonic()) > 0:
            time.sleep(min(LOOK, left))
            for each in watched:
                each.look()
        took = kernel_side.between(then, kernel_side.now(pid))
        if what is Counted:
            return took, [each.counts() for each in watched]
        return took, [(b''.join(each.data), each.names) for each in watched]
    except OSError as why:
        raise sampling.CannotWatch('its system calls cannot be watched: %s' % why) from None
    finally:
        for each in watched:
            each.close()


def seconds_for(seconds):
    """How long watch() takes at most."""
    return PLAIN + seconds + MATTER + len(KINDS) * (COUNT / (MOST_EVENTS // MOST_THREADS)
                                                    + CLOSING) + 2 * MATTER * CLOSING


def added(all_took):
    """The processor time, the time and the operations of several times together."""
    return {name: sum(took[name] for took in all_took)
            for name in ('own code', 'kernel', 'seconds', 'operations')}


def watch(pid, seconds, known, over=lambda: None):
    """`over` is called when nothing more is collected."""
    threads, plain = kernel_times(pid), []
    then = kernel_side.now(pid)
    for _ in range(PIECES):
        time.sleep(PLAIN / PIECES)
        later = kernel_side.now(pid)
        plain.append(kernel_side.between(then, later))
        then = later
    threads, part = busiest(threads, kernel_times(pid))
    kinds = [kind for kind in KINDS if (ENTER, kind) in known and (EXIT, kind) in known]
    often, counting = collections.Counter(), []
    for group in groups(kinds, MOST_EVENTS // len(threads)):
        took, counts = during(pid, COUNT, threads, group, known, Counted)
        counting.append(took)
        for each in counts:
            often.update({kind: count / took['seconds'] for kind, count in each.items()})
    asked = [kind for kind, count in often.most_common() if count]
    parts = groups(asked[:MATTER], max(1, (MOST_EVENTS // len(threads) - 1) // 2))
    timing, times, lost, pieces = [], {}, 0, []
    for group in parts:
        took, records = during(pid, max(1, seconds / len(parts)), threads, group, known, Timed)
        timing.append(took)
        pieces.append((took['seconds'], records))
    over()
    for lasted, records in pieces:
        into = collections.defaultdict(lambda: [0, 0, 0])
        for data, names in records:
            lost += spent(data, names, into)
        for kind, (calls, busy, waited) in into.items():
            times[kind] = {'calls': calls / lasted, 'computed': busy / 1e9 / lasted,
                           'waited': waited / 1e9 / lasted}
    return {'plain': added(plain), 'counting': added(counting), 'timing': added(timing),
            'each second before': [computed(took) for took in plain],
            'threads': len(threads), "part of the kernel's time": part, 'lost': lost,
            'calls a second': dict(often.most_common()), 'times a second': times,
            'rounds': len(counting) + len(parts),
            'without a number': [kind for kind in KINDS if kind not in kinds]}


def computed(took):
    """Processors that were busy."""
    return (took['own code'] + took['kernel']) / took['seconds']


def cost(found, name):
    """How much more the program computed than before, while it was asked as much; from 0."""
    return computed(found[name]) / computed(found['plain']) - 1 if found[name]['seconds'] else 0


def lines(found, rate, held):
    """`rate` is the requests a second that were answered meanwhile. `held`: somebody set it, so
    it was the same with and without the watching."""
    plain, timing = found['plain'], found['timing']
    if not computed(plain) or not rate:
        return ['it did not compute, or answered nothing, so no call is told']
    if not timing['seconds']:
        return ['it made no system call that is known here']
    # The calls' times have what the watching adds to them, so they are parts of the time in which
    # they were watched and not of the time before.
    whole, kernel = computed(timing), timing['kernel'] / timing['seconds']
    each = kernel_side.each
    out = ['', 'by system call, in a load of its own. While they were watched, the kernel had '
           '%.1f %% of the processor time (%.1f %% before, by a clock that looks at it a few '
           'hundred times a second):' % (100 * kernel / whole,
                                         100 * plain['kernel'] / plain['seconds']
                                         / computed(plain)), '',
           '   share  for a request  us for each  waits, us  call']
    times = sorted(found['times a second'].items(), key=lambda its: -its[1]['computed'])
    for kind, its in times:
        out.append('%6.1f %%  %13s  %11.2f  %9.1f  %s' % (
            100 * its['computed'] / whole, each(its['calls'], rate),
            1e6 * its['computed'] / its['calls'], 1e6 * its['waited'] / its['calls'], kind))
    rest = kernel - sum(its['computed'] for _, its in times)
    out.append('%6.1f %%  %13s  %11s  %9s  in no call above: page faults, interrupts, switches '
               'to others, the way in and out' % (100 * rest / whole, '', '', ''))
    fewer = ['%s %s' % (kind, each(count, rate)) for kind, count in found['calls a second'].items()
             if count and kind not in found['times a second']]
    if fewer:
        out.append('counted alone, for a request: ' + ', '.join(fewer))
    enters = found['calls a second'].get('io_uring_enter', 0)
    if enters and plain['operations']:
        out.append('io_uring: %s operations for each io_uring_enter'
                   % each(plain['operations'] / plain['seconds'], enters))
    if rest < -0.1 * kernel:
        out.append("THE CALLS ARE MORE than the kernel's time, by more than a tenth: don't "
                   'believe these shares')
    out += ['', '%d threads were watched, with %.0f %% of the time in the kernel' % (
        found['threads'], 100 * found["part of the kernel's time"])]
    if found['rounds'] > 2:
        out.append('that needs more than %d events at once, so it went in %d rounds, one after '
                   'the other' % (MOST_EVENTS, found['rounds']))
    if found['lost']:
        out.append('%d records were lost, so there are more calls than this says' % found['lost'])
    if found['without a number']:
        out.append('the kernel has no number of ' + ', '.join(found['without a number']))
    if held:
        out.append('the watching cost the server %+.0f %% of processor time while it counted, and '
                   '%+.0f %% while it took times' % (100 * cost(found, 'counting'),
                                                     100 * cost(found, 'timing')))
        before = found['each second before']
        out.append('without it, one second differed from another by up to %.0f %%'
                   % (100 * (max(before) - min(before)) / computed(plain)))
        if cost(found, 'timing') > TOO_DEAR:
            out.append('that is much: the calls that are made most often look dearer than they are')
    else:
        out.append('what the watching cost is not known without a rate that was set')
    out.append('every other program paid about 0.05 us for each of its calls meanwhile, the load '
               'tool and the databases too')
    return out
