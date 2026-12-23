"""Runs a command so that nothing it started outlives it.

`run` starts this file as a small supervisor (`contain.py PARENT COMMAND...`), which starts
the command and adopts whatever the command leaves behind (Linux's PR_SET_CHILD_SUBREAPER:
an orphan's new parent is the supervisor, also when it moved to a session of its own, as a
browser or a network lab's helper does). The supervisor ends every such process when the
command ends, when `run` reaches its time limit or is interrupted, and when the program
that called `run` dies, however it dies (PR_SET_PDEATHSIG).

Killing the process that `subprocess.run(..., shell=True, timeout=S)` started was not
enough: that is the shell, and the test under it ran on. One such test kept a browser open
through a measurement on another worker's behalf (plan/self-reviews/2026-12-23-tools-ci-fuzz.md).
"""
import ctypes
import os
import signal
import subprocess
import sys
import time

PR_SET_PDEATHSIG = 1
PR_SET_CHILD_SUBREAPER = 36
GRACE = 3  # seconds between SIGTERM and SIGKILL
GIVE_UP = 5  # seconds after SIGKILL: a process stuck in the kernel is left


def run(cmd, timeout=None, **kwargs):
    """subprocess.run(cmd, capture_output=True, text=True, ...) for a list, or for a string,
    which /bin/sh runs: its CompletedProcess (a command that a signal ended has the status
    128 + the signal). subprocess.TimeoutExpired past `timeout` seconds. However it ends,
    every process the command started has ended too. `stdout` and `stderr` may name a file
    to write instead."""
    if isinstance(cmd, str):
        cmd = ['/bin/sh', '-c', cmd]
    kwargs = {'stdout': subprocess.PIPE, 'stderr': subprocess.PIPE, **kwargs}
    p = subprocess.Popen([sys.executable, '-I', os.path.abspath(__file__), str(os.getpid())]
                         + cmd, text=True, errors='replace', start_new_session=True, **kwargs)
    try:
        out, err = p.communicate(timeout=timeout)
    except BaseException:
        p.terminate()
        try:
            p.communicate(timeout=GRACE + GIVE_UP + 5)
        except subprocess.TimeoutExpired:
            p.kill()
        raise
    return subprocess.CompletedProcess(cmd, p.returncode, out, err)


# ---- the supervisor --------------------------------------------------------------------

class Stop(Exception):
    pass


def stop(*_):
    raise Stop


def descendants():
    """The PIDs of the processes below this one that have not ended."""
    children = {}
    for d in os.listdir('/proc'):
        if d.isdigit():
            try:
                with open('/proc/%s/stat' % d, encoding='utf-8', errors='replace') as f:
                    # `PID (NAME) STATE PPID ...`: NAME may hold spaces and parentheses.
                    state, parent = f.read().rpartition(')')[2].split()[:2]
            except OSError:
                continue
            children.setdefault(int(parent), []).append((int(d), state))
    out, todo = [], [os.getpid()]
    while todo:
        for pid, state in children.get(todo.pop(), ()):
            todo.append(pid)
            if state not in 'ZX':
                out.append(pid)
    return out


def end_descendants():
    """SIGTERM to every process below this one, and SIGKILL to those still there after
    GRACE seconds (and to what they start meanwhile)."""
    start, sent = time.monotonic(), set()
    while True:
        try:
            while os.waitpid(-1, os.WNOHANG)[0]:
                pass
        except ChildProcessError:
            pass
        left = descendants()
        waited = time.monotonic() - start
        if not left or waited > GRACE + GIVE_UP:
            return
        for pid in left:
            if waited > GRACE or pid not in sent:
                sent.add(pid)
                try:
                    os.kill(pid, signal.SIGKILL if waited > GRACE else signal.SIGTERM)
                except OSError:
                    pass
        time.sleep(0.01)


def supervise(parent, cmd):
    signal.signal(signal.SIGTERM, stop)
    status = 128 + signal.SIGTERM
    try:
        libc = ctypes.CDLL(None, use_errno=True)
        for option, value in ((PR_SET_CHILD_SUBREAPER, 1), (PR_SET_PDEATHSIG, signal.SIGTERM)):
            if libc.prctl(option, ctypes.c_ulong(value), 0, 0, 0) != 0:
                raise OSError(ctypes.get_errno(), 'prctl %d' % option)
        if os.getppid() != parent:  # it died before PR_SET_PDEATHSIG
            return status
        status = subprocess.Popen(cmd).wait()
    except Stop:
        pass
    finally:
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        end_descendants()
    return status if status >= 0 else 128 - status


if __name__ == '__main__':
    sys.exit(supervise(int(sys.argv[1]), sys.argv[2:]))
