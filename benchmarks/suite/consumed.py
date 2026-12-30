"""What a long run takes of the disks: the shop's tables, PostgreSQL's log of changes, and the files
that the programs of the run write. suite_long.py looks with it from before the load to its end.

What grows with the work is told and is no fault: each order of `browse` is new rows. A fault is
what grows without that: a table whose rows stay as many, or a file of the server's.
"""
import contextlib
import os
import shutil
import subprocess
import threading
import time

CLUSTER, LOG, RUN = PLACES = 'tables', 'log of changes', 'files of the programs'
FOUND = ("the programs' own files grew", 'the server wrote files',
         'tables grew whose rows stay as many')
EVERY = 10  # seconds from one look at the files to the next
LEAST_FREE = 3_000_000_000  # bytes on a disk, below which a run is ended
FILES = 5_000_000  # bytes that the programs may write into files of their own in one run
SAME_ROWS = 50_000_000  # and by which those tables may grow in the second half of a run
GROWING = 'orders', 'order_lines'  # `browse` adds rows to these alone
# The tables of GROWING with their indexes, all tables, and the last order's id, which tells how
# many came: a count of the rows would take seconds of the load.
TABLES = """select %s, pg_database_size(current_database()), (select max(id) from orders);""" % (
    ' + '.join("pg_total_relation_size('%s')" % each for each in GROWING))


def size_of(folder, but=()):
    """The bytes that the files below it take of the disk. Files come and go meanwhile."""
    whole = 0
    for where, folders, files in os.walk(folder):
        folders[:] = [each for each in folders if os.path.join(where, each) not in but]
        for each in files:
            with contextlib.suppress(OSError):
                its = os.lstat(os.path.join(where, each))
                whole += its.st_blocks * 512
    return whole


def written_by(process):
    """The bytes that a process of this system has written into files so far; None: not known."""
    with (contextlib.suppress(OSError, StopIteration),
          open('/proc/%d/io' % process, encoding='ascii') as f):
        return next(int(line.split()[1]) for line in f if line.startswith('write_bytes'))
    return None


def written_on_windows(process):
    """The same of a program there, with what it wrote into pipes. Sockets are not among them."""
    said = subprocess.run(
        ['/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe', '-NoProfile', '-Command',
         "(Get-CimInstance Win32_Process -Filter 'ProcessId=%d').WriteTransferCount" % process],
        stdin=subprocess.DEVNULL, capture_output=True, check=False, cwd='/mnt/c').stdout.strip()
    return int(said) if said.isdigit() else None


class Watch:
    """Looks from start() to stop(). `takes` gives the bytes of PLACES, `disks` are {name: a folder
    on it}, `tables` gives TABLES' three numbers, `written` how many bytes the server wrote so far
    or None, and `full` is called once when a disk has hardly any room left."""

    def __init__(self, takes, disks, tables, written, full, every=EVERY):
        self.takes, self.disks, self.tables, self.full = takes, disks, tables, full
        self.every, self.looks, self.counted, self.why = every, [], [], ''
        self.written, self.wrote = written, []
        self.ending, self.thread = threading.Event(), None

    def look(self):
        now = {'at': time.monotonic(),
               'free': {name: shutil.disk_usage(its).free for name, its in self.disks.items()}}
        try:
            now.update(zip(PLACES, self.takes(), strict=True))
        except Exception:  # databases that have ended with their machine say nothing more
            if not self.looks:
                raise
            now = {**self.looks[-1], **now}
        self.looks.append(now)
        low = [name for name, free in now['free'].items() if free < LEAST_FREE]
        if low and not self.why:
            self.why = 'the run was ended, since %s had less than %.0f GB of room left' % (
                ' and '.join(low), LEAST_FREE / 1e9)
            self.full()

    def count(self):
        """What the tables hold now. It is asked three times, since that takes of the databases."""
        self.counted.append([time.monotonic(), *self.tables()])

    def start(self, seconds):
        """Of a load that takes so many."""
        self.look()
        self.count()
        self.wrote.append(self.written())

        def go_on():
            half = time.monotonic() + seconds / 2
            while not self.ending.wait(self.every):
                self.look()
                if len(self.counted) == 1 and time.monotonic() >= half:
                    self.count()
        self.thread = threading.Thread(target=go_on, daemon=True)
        self.thread.start()

    def stop(self):
        """What it saw, for found_in() and told_of()."""
        self.ending.set()
        self.thread.join()
        with contextlib.suppress(Exception):  # databases that ended are the load tool's to tell
            self.count()
        self.look()
        self.wrote.append(self.written())
        begin = self.looks[0]['at']
        looks = [{**each, 'at': round(each['at'] - begin, 1)} for each in self.looks]
        return {'why': self.why, 'looks': looks, 'written': self.wrote,
                'tables': [[round(at - begin, 1), *its] for at, *its in self.counted]}


def grown(kept, name):
    return kept['looks'][-1][name] - kept['looks'][0][name]


def written(kept):
    """What the server wrote itself; None: not known."""
    first, last = kept['written']
    return None if first is None or last is None else last - first


def found_in(kept):
    """The faults of a run, each as one of FOUND."""
    out = []
    if grown(kept, RUN) > FILES:
        out.append(FOUND[0])
    if (written(kept) or 0) > FILES:
        out.append(FOUND[1])
    if len(kept['tables']) == 3:
        _, middle, last = (every - growing for _, growing, every, _ in kept['tables'])
        if last - middle > SAME_ROWS:
            out.append(FOUND[2])
    return out


def told_of(kept, size_text):
    """A sentence on a run, whatever became of it."""
    looks, first, last = kept['looks'], kept['tables'][0], kept['tables'][-1]
    took, orders = looks[-1]['at'], last[3] - first[3]
    rows = last[1] - first[1]
    out = 'in %.0f s the tables grew by %s' % (took, size_text(max(0, last[2] - first[2])))
    if orders > 0:
        out += ', %.0f bytes for each of {:,} orders'.format(orders) % (rows / orders)
    out += ('; PostgreSQL\'s log of changes took %s of the disk at most, and the files of the '
            'programs grew by %s' % (size_text(max(look[LOG] for look in looks)),
                                     size_text(max(0, grown(kept, RUN)))))
    wrote = written(kept)
    out += '; the server itself wrote %s' % (
        'what nobody saw' if wrote is None else size_text(wrote))
    return out + '. Free: ' + ', '.join('%s %s, before that %s' % (
        name, size_text(free), size_text(looks[0]['free'][name]))
        for name, free in looks[-1]['free'].items())
