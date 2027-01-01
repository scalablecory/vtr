"""What the system itself counts of a running program, with no rights and at no cost to it: its
processor time in the kernel, how often its threads were switched, page faults, and the operations
of its io_uring rings. On Windows its reads, writes and other calls for a device.

  now(pid)            what Linux has counted until now; of_windows(pid) for a program there
  between(then, now)  what came in between
  lines(took, rate)   the same for each request, as text

It doesn't say by which system call the time went: calls.py does, where it may.
benchmarks/suite/suite_trace.py is the user.
"""
import contextlib
import json
import os
import re
import subprocess
import time

import uprof

RING = 'anon_inode:[io_uring]'
AROUND = 1 << 32  # where a ring's numbers begin again
ASKED = 100  # times, a millisecond apart, until a ring's numbers are given up
SWITCHES = {'voluntary_ctxt_switches': 'sleeps', 'nonvoluntary_ctxt_switches': 'put aside'}
WINDOWS = {'ReadOperationCount': 'reads', 'WriteOperationCount': 'writes',
           'OtherOperationCount': 'others', 'ReadTransferCount': 'bytes read',
           'WriteTransferCount': 'bytes written', 'PageFaults': 'page faults'}
NOT_ON_WINDOWS = (
    "On Windows the kernel's time is not divided: what can name its work there needs an",
    "administrator. A socket's calls count as others, and registered I/O may be missing.")


def switches_of(pid):
    """{thread: {'sleeps': n, 'put aside': n}} of those that are there."""
    found = {}
    for tid in os.listdir('/proc/%d/task' % pid):
        with contextlib.suppress(FileNotFoundError, ProcessLookupError), open(
                '/proc/%d/task/%s/status' % (pid, tid), encoding='utf-8', errors='replace') as f:
            found[int(tid)] = {SWITCHES[name]: int(count) for name, count in re.findall(
                r'^(\w+):\s+(\d+)$', f.read(), re.M) if name in SWITCHES}
    return found


def ring_of(path):
    """(operations taken by the kernel, completed) of the ring whose `fdinfo` is at `path`. While
    the kernel works on a ring it tells nothing of it, so this asks again for a tenth of a second.
    None: it never told, as a kernel that leaves these numbers out."""
    for _ in range(ASKED):
        with open(path, encoding='utf-8') as f:
            told = dict(re.findall(r'^(SqHead|CqTail):\s+(\d+)$', f.read(), re.M))
        if len(told) == 2:
            return int(told['SqHead']), int(told['CqTail'])
        time.sleep(0.001)
    return None


def rings_of(pid):
    """{descriptor: ring_of()'s answer} of its io_uring rings."""
    found = {}
    for name in os.listdir('/proc/%d/fd' % pid):
        with contextlib.suppress(FileNotFoundError):
            if os.readlink('/proc/%d/fd/%s' % (pid, name)) == RING:
                found[int(name)] = ring_of('/proc/%d/fdinfo/%s' % (pid, name))
    return found


def now(pid):
    with open('/proc/%d/stat' % pid, encoding='ascii', errors='replace') as f:
        fields = f.read().rpartition(')')[2].split()
    ticks = os.sysconf('SC_CLK_TCK')
    return {'at': time.monotonic(), 'own code': int(fields[11]) / ticks,
            'kernel': int(fields[12]) / ticks, 'page faults': int(fields[7]) + int(fields[9]),
            'threads': switches_of(pid), 'rings': rings_of(pid)}


def of_windows(pid):
    """The same of a program of this user on Windows. It takes about a second."""
    said = subprocess.run(
        [uprof.POWERSHELL, '-NoProfile', '-NonInteractive', '-Command',
         'Get-CimInstance Win32_Process -Filter "ProcessId=%d" | Select-Object KernelModeTime, '
         'UserModeTime, %s | ConvertTo-Json -Compress' % (pid, ', '.join(WINDOWS))],
        cwd='/mnt/c', stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=60,
        check=False).stdout
    if not said.strip():
        raise ValueError('no program %d runs on Windows, or it is not of this user' % pid)
    told = json.loads(said)
    return {'at': time.monotonic(), 'own code': told['UserModeTime'] / 1e7,
            'kernel': told['KernelModeTime'] / 1e7,
            **{ours: told[theirs] for theirs, ours in WINDOWS.items()}}


def between(then, later):
    """What was counted meanwhile. A thread that ended takes its switches with it, and one that
    began has all its own."""
    took = {name: later[name] - then[name] for name in later if name not in (
        'at', 'threads', 'rings')}
    took['seconds'] = later['at'] - then['at']
    if 'threads' not in later:
        return took
    for name in SWITCHES.values():
        took[name] = sum(its[name] - then['threads'].get(tid, {}).get(name, 0)
                         for tid, its in later['threads'].items())
    took['threads that ended'] = len(set(then['threads']) - set(later['threads']))
    took['rings'] = len(later['rings'])
    took['rings that told nothing'] = len({ring for its in (then, later) for ring, told
                                           in its['rings'].items() if told is None})
    if took['rings that told nothing']:
        return took
    for place, name in enumerate(('operations', 'completions')):
        took[name] = sum((its[place] - then['rings'].get(ring, (0, 0))[place]) % AROUND
                         for ring, its in later['rings'].items())
    return took


def each(count, requests):
    """'1.04', '0.0021' or '12,345': a count for each request."""
    value = count / requests
    return '%.3g' % value if value < 999.5 else '{:,.0f}'.format(value)


def lines(took, rate):
    """`rate` is the requests a second that were answered meanwhile."""
    requests = rate * took['seconds']
    whole = took['own code'] + took['kernel']
    if not requests or not whole:
        return ['nothing was answered, or it did not compute, so nothing is said for a request']
    out = ['%.3f ms of processor time for a request, %.0f %% of it in the kernel' % (
        1000 * whole / requests, 100 * took['kernel'] / whole)]
    if 'reads' in took:
        return [*out, 'for a request: %s reads, %s writes and %s other calls for a device, '
                '%s page faults' % tuple(each(took[name], requests) for name in (
                    'reads', 'writes', 'others', 'page faults')), *NOT_ON_WINDOWS]
    out.append('for a request: a thread slept %s times and was put aside for others %s times, '
               '%s page faults' % tuple(each(took[name], requests) for name in (
                   'sleeps', 'put aside', 'page faults')))
    if took['threads that ended']:
        out.append('%d threads ended meanwhile, and their sleeps are not counted'
                   % took['threads that ended'])
    if took['rings that told nothing']:
        out.append('io_uring: not counted, since the kernel told nothing of %d of its rings'
                   % took['rings that told nothing'])
    elif took['rings']:
        out.append('io_uring: %s operations and %s completions for a request, %s operations for '
                   'each sleep; which ones, only the server knows' % (
                       each(took['operations'], requests), each(took['completions'], requests),
                       each(took['operations'], took['sleeps']) if took['sleeps'] else 'no'))
    return out
