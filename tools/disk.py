"""How much room the disk of a checkout has: tools/check.py warns before it builds, and `merge.py
builds` says it."""
import os
import shutil

LEAST = 40  # GB: what five workers build in a day
# Under WSL 2 the checkout's disk is a file on this one, which grows as it is written to and says
# that it has a terabyte however full this one is.
HOST = '/mnt/c'


def gigabytes(size):
    return '%.1f GB' % (size / 1e9)


def free(root, host=HOST, usage=shutil.disk_usage, mounted=os.path.ismount):
    """(bytes free, the disk's name) of the fuller of the two."""
    places = [(usage(root).free, 'the disk')]
    if mounted(host):
        places.append((usage(host).free, 'Windows\' disk'))
    return min(places)


def warning(root, **kwargs):
    """What to print when less than LEAST is free, or None."""
    room, name = free(root, **kwargs)
    return None if room >= LEAST * 1e9 else (
        '[note] %s has only %s free: tools/merge.py builds says which worktrees\' build folders '
        'can go' % (name, gigabytes(room)))
