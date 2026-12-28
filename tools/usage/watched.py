"""For the tests of examples that make a file with a secret in it: where it goes, and whether the
file was its user's alone from its first moment, or only at the end (Linux on x86-64 or AArch64)."""
import ctypes
import os
import pathlib
import signal

PTRACE_TRACEME, PTRACE_SYSCALL = 0, 24  # linux/ptrace.h


def keep_in(folder):
    """What the programs that this script starts keep for their user (secrets::path_for) lies in
    `folder` from now on, and not in this user's own."""
    os.environ.update(XDG_DATA_HOME=str(folder), LOCALAPPDATA=str(folder))
    # Only what this names reaches a Windows program that is started from Linux.
    os.environ['WSLENV'] = ':'.join(filter(None, [os.environ.get('WSLENV'), 'LOCALAPPDATA/p']))


def rights_at_each_stop(command, folder, file, changed_to=None):
    """Runs `command` in `folder`, and stops it before and after each call of the system: its
    status, and the set of rights that `file`, or a file beside it whose name goes on after that
    one, had at any of these stops, for a user who hides nothing (umask 0). They get the rights
    `changed_to` as soon as they are there, as if their disk knew no others."""
    file = pathlib.Path(file)
    ptrace = ctypes.CDLL(None, use_errno=True).ptrace
    ptrace.argtypes = [ctypes.c_long, ctypes.c_long, ctypes.c_void_p, ctypes.c_void_p]
    ptrace.restype = ctypes.c_long
    child = os.fork()
    if child == 0:
        try:
            os.chdir(folder)
            os.umask(0)
            nowhere = os.open(os.devnull, os.O_WRONLY)
            os.dup2(nowhere, 1)
            os.dup2(nowhere, 2)
            # ASan's search for leaks does not work in a program that is watched.
            os.environ['ASAN_OPTIONS'] = os.environ.get('ASAN_OPTIONS', '') + ':detect_leaks=0'
            if ptrace(PTRACE_TRACEME, 0, None, None) == 0:
                os.execv(command[0], command)
        finally:
            os._exit(99)
    seen = set()
    while True:
        _, status = os.waitpid(child, 0)
        if not os.WIFSTOPPED(status):
            return os.waitstatus_to_exitcode(status), seen
        # The child stands still, so what is listed is there. A name that begins like the file's is
        # a file that gets its name at the end.
        for one in file.parent.glob(file.name + '*'):
            seen.add(one.stat().st_mode & 0o777)
            if changed_to is not None:
                one.chmod(changed_to)
        stopped = os.WSTOPSIG(status)
        ptrace(PTRACE_SYSCALL, child, None, None if stopped == signal.SIGTRAP else stopped)


def show_rights(command, folder, file):
    """Runs `command`, which makes `file`, twice: as it is, and on a disk that knows no rights,
    where everybody has them all and no secret may stay. Ends the test when a rule is broken. A
    script in the program's place (tools/usage/careless.py) is not watched: its children are
    not, and they do the work."""
    file = pathlib.Path(file)
    with open(command[0], 'rb') as program:
        if program.read(4) != b'\x7fELF':
            return
    ended, rights = rights_at_each_stop(command, folder, file)
    if ended != 0 or rights != {0o600}:
        raise SystemExit('it ends with %d, and %s had the rights %s'
                         % (ended, file.name, [oct(r) for r in rights]))
    file.unlink()
    ended, _ = rights_at_each_stop(command, folder, file, changed_to=0o777)
    if ended != 1 or any(file.parent.glob(file.name + '*')):
        raise SystemExit('%s is there for others to read, and it ended with %d'
                         % (file.name, ended))
