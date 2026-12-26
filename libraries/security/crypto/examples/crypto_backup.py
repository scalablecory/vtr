"""Runs crypto_backup (the command given): a letter is locked, lost and brought back, and then
its box, its name and the key are changed."""
import ctypes
import os
import pathlib
import signal
import subprocess
import sys
import tempfile

PTRACE_TRACEME, PTRACE_SYSCALL = 0, 24


def rights_at_each_stop(arguments, folder, file, changed_to=None):
    """The program's status, and the set of rights that `file` had while it ran, for a user who
    hides nothing (umask 0). The file gets the rights `changed_to` as soon as it is there."""
    ptrace = ctypes.CDLL(None, use_errno=True).ptrace
    ptrace.argtypes = [ctypes.c_long, ctypes.c_long, ctypes.c_void_p, ctypes.c_void_p]
    ptrace.restype = ctypes.c_long
    child = os.fork()
    if child == 0:
        try:
            os.chdir(folder)
            os.umask(0)
            os.dup2(os.open(os.devnull, os.O_WRONLY), 1)
            # ASan's search for leaks does not work in a program that is watched.
            os.environ['ASAN_OPTIONS'] = os.environ.get('ASAN_OPTIONS', '') + ':detect_leaks=0'
            if ptrace(PTRACE_TRACEME, 0, None, None) == 0:
                os.execv(sys.argv[1], sys.argv[1:] + arguments)
        finally:
            os._exit(99)
    seen = set()
    while True:
        _, status = os.waitpid(child, 0)
        if not os.WIFSTOPPED(status):
            break
        if file.exists():
            seen.add(file.stat().st_mode & 0o777)
            if changed_to is not None:
                file.chmod(changed_to)
        stopped = os.WSTOPSIG(status)
        ptrace(PTRACE_SYSCALL, child, None, None if stopped == signal.SIGTRAP else stopped)
    return os.waitstatus_to_exitcode(status), seen


with tempfile.TemporaryDirectory() as name:
    folder = pathlib.Path(name)
    letter, key = folder / 'letter.txt', folder / 'backup.key'

    def run(*arguments):
        done = subprocess.run(sys.argv[1:] + list(arguments), cwd=folder, capture_output=True,
                              text=True)
        print('$ crypto_backup', *arguments)
        print(done.stdout + done.stderr, end='')

    letter.write_bytes(b'We meet at 8.')
    run('lock', 'letter.txt')
    letter.unlink()
    run('open', 'letter.txt')
    print('$ cat letter.txt\n' + letter.read_text())

    box = (folder / 'letter.txt.locked').read_bytes()
    letter.unlink()
    (folder / 'will.txt.locked').write_bytes(box)
    print('# somebody calls the box will.txt.locked')
    run('open', 'will.txt')
    (folder / 'letter.txt.locked').write_bytes(box[:20] + bytes([box[20] ^ 1]) + box[21:])
    print('# somebody changes one bit of letter.txt.locked')
    run('open', 'letter.txt')
    key.write_bytes(b'')
    print('# backup.key is empty')
    run('open', 'letter.txt')

    # Without a word unless it goes wrong: a box in another folder, by another path, still
    # opens, and the key is not locked into a box that only it opens.
    key.unlink()

    def status(*arguments):
        return subprocess.run(sys.argv[1:] + list(arguments), cwd=folder, check=False,
                              stdout=subprocess.DEVNULL).returncode

    (folder / 'note').write_bytes(b'9 o\'clock')
    (folder / 'sub').mkdir()
    if status('lock', './note') != 0:
        sys.exit('it does not lock ./note')
    (folder / 'note.locked').rename(folder / 'sub' / 'note.locked')
    if status('open', 'sub/note') != 0 or (folder / 'sub/note').read_bytes() != b'9 o\'clock':
        sys.exit('a box that has moved does not open')
    if status('lock', './backup.key') == 0:
        sys.exit('it locked its own key')

    # The same, on Linux: a file whose size is said to be 0 is locked
    # with all that is in it, and a full disk (here a limit) leaves no half of a file behind.
    if pathlib.Path('/proc/version').exists() and not sys.argv[1].endswith('.exe'):
        import resource

        def quiet(*arguments, **options):
            return subprocess.run(sys.argv[1:] + list(arguments), cwd=folder, text=True,
                                  stdout=subprocess.PIPE, check=False, **options)

        key.unlink()
        version = folder / 'version'
        version.symlink_to('/proc/version')
        text = version.read_bytes()
        quiet('lock', 'version')
        version.unlink()
        if quiet('open', 'version').returncode != 0 or version.read_bytes() != text:
            sys.exit('it lost what is in /proc/version')

        (folder / 'long').write_bytes(bytes(100_000))
        full = quiet('lock', 'long', restore_signals=False, preexec_fn=lambda: resource.setrlimit(
            resource.RLIMIT_FSIZE, (50_000, 50_000)))
        if full.returncode != 1 or 'full' not in full.stdout or (folder / 'long.locked').exists():
            sys.exit('on a full disk: ' + full.stdout)

        # The key is its user's alone from its first moment, not only at the end: the program is
        # stopped before and after each call of the system, and the file looked at each time.
        key.unlink()
        (folder / 'sub/note.locked').unlink()
        ended, rights = rights_at_each_stop(['lock', 'sub/note'], folder, key)
        if ended != 0 or rights != {0o600}:
            sys.exit('it ends with %d, and backup.key had the rights %s'
                     % (ended, [oct(r) for r in rights]))

        # On a disk that knows no rights, everybody has them all: there it makes no key.
        key.unlink()
        ended, _ = rights_at_each_stop(['lock', 'sub/note'], folder, key, changed_to=0o777)
        if ended != 1 or key.exists():
            sys.exit('it left a key that others can read, and ended with %d' % ended)
