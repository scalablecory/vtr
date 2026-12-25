"""Runs a command that finds a mutant at its file's own path, while the file itself stays whole
for everybody else:

    shown.py PATH MUTANT COMMAND...    COMMAND, with the content of the file MUTANT at PATH

The command runs in a user and a mount namespace of its own (Linux; no privilege is needed), in
which MUTANT is mounted over PATH. So several mutants of one file compile at the same time, and
no include path, compiler option or text of a message differs from an ordinary build's: a copy
in a directory put in front of the include path can be hidden by a directory before it, and
then reads as a mutant that nothing noticed. The mount goes with the command."""
import ctypes
import os
import subprocess
import sys

CLONE_NEWNS = 0x20000
CLONE_NEWUSER = 0x10000000
MS_BIND = 4096
MS_REC = 16384
MS_PRIVATE = 1 << 18
# The status when the mutant could not be shown, so that the command did not run.
NOT_SHOWN = 96


def command(path, mutant, cmd):
    """`cmd`, a list, with the file `mutant` shown at `path`."""
    return [sys.executable, '-I', os.path.abspath(__file__), path, mutant, *cmd]


def works(scratch):
    """Whether this machine can: tried with two files in the directory `scratch`."""
    path, mutant = (os.path.join(scratch, 'shown-' + n) for n in ('file', 'mutant'))
    for name in (path, mutant):
        with open(name, 'w', encoding='utf-8') as f:
            f.write(name)
    p = subprocess.run(command(path, mutant, ['cat', path]), capture_output=True, text=True)
    with open(path, encoding='utf-8') as f:
        return p.stdout == mutant and f.read() == path


def write(path, text):
    with open(path, 'w', encoding='ascii') as f:
        f.write(text)


def show(path, mutant):
    """Mounts `mutant` over `path` for this process and those it starts; OSError when it
    cannot."""
    libc = ctypes.CDLL(None, use_errno=True)

    def call(name, *args):
        if getattr(libc, name)(*args) != 0:
            raise OSError(ctypes.get_errno(), '%s: %s' % (name, os.strerror(ctypes.get_errno())))
    uid, gid = os.getuid(), os.getgid()
    call('unshare', CLONE_NEWUSER | CLONE_NEWNS)
    write('/proc/self/setgroups', 'deny')
    write('/proc/self/uid_map', '%d %d 1' % (uid, uid))
    write('/proc/self/gid_map', '%d %d 1' % (gid, gid))
    call('mount', None, b'/', None, ctypes.c_ulong(MS_REC | MS_PRIVATE), None)
    call('mount', os.fsencode(mutant), os.fsencode(path), None, ctypes.c_ulong(MS_BIND), None)
    if not os.path.samefile(mutant, path):
        raise OSError('%s is not the mutant after the mount' % path)


def main(path, mutant, *cmd):
    try:
        show(path, mutant)
    except OSError as e:
        print('shown.py: %s' % e, file=sys.stderr)
        return NOT_SHOWN
    sys.stdout.flush()
    os.execvp(cmd[0], cmd)


if __name__ == '__main__':
    sys.exit(main(*sys.argv[1:]))
