"""`check.py test --stack SIZE`: a test's program with a small stack, to see a recursion or a nest
of tasks that its 8 MB hide (at -O0 and -Og a task's resumption is a call, so tasks that wake
each other can nest without end). Linux ends a program that needs more with SIGSEGV.

Only the program gets the limit: its driver (tools/usage/run_example.py) and ctest have theirs, so
it is started without ctest. What the program starts itself inherits the limit, and so does the
stack of each thread that asks for no size of its own. Under a sanitizer, whose frames are several
times as large, a crash says little."""
import argparse
import os
import re

LEAST = 64 << 10  # below, a program's own start needs most of it: arguments, the loader


def size(text):
    """The bytes of `256K`, `1M` or `65536`."""
    m = re.fullmatch(r'(\d+)([KkMm]?)', text)
    if not m:
        raise argparse.ArgumentTypeError('%r is no size: 256K, 1M or a number of bytes' % text)
    value = int(m.group(1)) << {'': 0, 'k': 10, 'm': 20}[m.group(2).lower()]
    if value < LEAST:
        raise argparse.ArgumentTypeError('%s is too small for any program: at least %dK' % (
            text, LEAST >> 10))
    return value


def said(value):
    return '%dK' % (value >> 10) if value % 1024 == 0 else str(value)


def command(words, build_dir, value):
    """A test's command with its program under the limit: the first word, or the one that
    run_example.py runs. None when that is no program of `build_dir`'s, but a script that starts
    one."""
    i = words.index('--') + 1 if '--' in words else 0
    if words[i:] and words[i].startswith(build_dir + os.sep) and \
            not words[i].endswith(('.py', '.sh')):
        # The soft limit alone, which is what the kernel and pthread_create go by.
        return [*words[:i], 'prlimit', '--stack=%d:' % value, *words[i:]]
    return None
