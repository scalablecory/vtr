"""Keeps what a run of conformance.py said when it ends without a verdict, whatever ended it.

Who runs it thirty times in a row looks at the verdicts alone. A run without one had an output that
nobody had (2026-12-29), so its cause was never found.
"""
import contextlib
import datetime
import glob
import os
import shutil
import sys
import traceback

FOLDER = 'without-a-verdict'  # in database.folder()
MOST = 20  # runs that are kept there


class Both:
    """Writes to a stream and to a file; all else is the stream's."""

    def __init__(self, stream, file):
        self.stream, self.file = stream, file

    def write(self, text):
        self.file.write(text)
        return self.stream.write(text)

    def flush(self):
        self.file.flush()
        self.stream.flush()

    def __getattr__(self, name):
        return getattr(self.stream, name)


class Output:
    """While it is entered, all that Python prints is in a file too. That goes when has_verdict()
    was called; else it stays, also when the run is killed."""

    def __init__(self, folder):
        now = datetime.datetime.now(datetime.UTC).strftime('%Y%m%dT%H%M%SZ')
        self.place = os.path.join(folder, FOLDER, '%s-%d' % (now, os.getpid()))
        self.verdict, self.told = False, False

    def __enter__(self):
        os.makedirs(self.place)
        for old in sorted(glob.glob(os.path.join(os.path.dirname(self.place), '*')))[:-MOST]:
            shutil.rmtree(old, ignore_errors=True)
        self.file = open(os.path.join(self.place, 'output.txt'), 'w', encoding='utf-8',
                         buffering=1)
        self.file.write(' '.join(sys.argv) + '\n')
        self.streams = sys.stdout, sys.stderr
        sys.stdout, sys.stderr = (Both(stream, self.file) for stream in self.streams)
        return self

    def __exit__(self, kind, why, trace):
        if not self.verdict:
            self.file.write(''.join(traceback.format_exception(kind, why, trace)) if kind else '')
            self.tell()
        sys.stdout, sys.stderr = self.streams
        self.file.close()
        if self.verdict:
            shutil.rmtree(self.place, ignore_errors=True)

    def has_verdict(self):
        self.verdict = True

    def take(self, *logs):
        """Copies them, before the next run writes its own in their place."""
        for name in logs:
            with contextlib.suppress(OSError):
                shutil.copy(name, self.place)

    def tell(self):
        """Once, where all is."""
        if not self.told:
            self.told = True
            print('no verdict: what it said, and the logs, are in', self.place, file=sys.stderr,
                  flush=True)
