"""Which running processes use a directory: asked before something in it is deleted
(tools/half_written.py, tools/worktree_builds.py). A process of another user is not seen."""
import os

from mutate import held


def inside(path, directory):
    return path == directory or path.startswith(directory + '/')


def users(directory, programs_only=False):
    """['NAME (PID): why'] of the processes that work in `directory`, run a program of it, have
    a file of it open or name one in their command, but this one; and but those that started
    this one where they only name it. With `programs_only` the first two alone count."""
    directory, found = os.path.realpath(directory), []
    above = held.ancestors()
    for pid in sorted(int(d) for d in os.listdir('/proc') if d.isdigit()):
        if pid == os.getpid():
            continue
        at = '/proc/%d/' % pid
        why = None
        try:
            if inside(os.readlink(at + 'cwd'), directory):
                why = 'works in it'
            elif inside(os.readlink(at + 'exe'), directory):
                why = 'is a program of it'
            elif not programs_only:
                if any(inside(link, directory) for link in open_files(at + 'fd')):
                    why = 'has a file of it open'
                elif pid not in above and names(read(at + 'cmdline'), directory):
                    why = 'names it in its command'
            if why:
                found.append('%s (%d): %s' % (read(at + 'comm').strip(), pid, why))
        except OSError:
            pass  # it has ended, or is another user's
    return found


def read(path):
    with open(path, encoding='utf-8', errors='replace') as f:
        return f.read()


def open_files(directory):
    for name in os.listdir(directory):
        try:
            yield os.readlink(os.path.join(directory, name))
        except FileNotFoundError:
            pass  # closed meanwhile


def names(command, directory):
    """Whether the command line holds the path of `directory` or of something in it."""
    at = command.find(directory)
    while at >= 0:
        if command[at + len(directory):][:1] in ('', '/', '\0', ' ', '"', "'", ':', ',', ';'):
            return True
        at = command.find(directory, at + 1)
    return False
