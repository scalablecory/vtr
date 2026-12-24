#!/usr/bin/env python3
"""Runs real programs with the shim preloaded, each beside a run without it.

    real_programs.py SHIM [TEST_BINARY...]

The installed ones must print the same bytes and exit with the same status both ways; one that
is not installed is skipped and named. A TEST_BINARY of this tree must pass both ways (its
output has times in it). First of all a program is asked for its mappings and for a block, so
that a preload that did nothing cannot pass for one that worked.
"""
import concurrent.futures
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

TIME_LIMIT = 60

ACTIVE = r'''
import ctypes
libc = ctypes.CDLL(None)
libc.free_sized.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
libc.malloc.restype = ctypes.c_void_p
libc.free_sized(libc.malloc(100), 100)
print("shim" if "malloc_shim" in open("/proc/self/maps").read() else "none")
'''

# Threads, processes, big and small objects.
PYTHON = r'''
import hashlib, json, os, threading
rows = [{"n": i, "text": "x" * (i % 700), "more": list(range(i % 50))} for i in range(20000)]
sums = [None] * 8
def work(at):
    copy = json.loads(json.dumps(rows[at::8]))
    sums[at] = hashlib.sha256(json.dumps(copy).encode()).hexdigest()
threads = [threading.Thread(target=work, args=(i,)) for i in range(8)]
for one in threads: one.start()
child = os.fork()
if child == 0:
    json.loads(json.dumps(rows))
    os._exit(0)
for one in threads: one.join()
print(sums, os.waitpid(child, 0)[1])
'''

CPLUSPLUS = r'''
#include <algorithm>
#include <iostream>
#include <map>
#include <regex>
#include <string>
int main() {
  std::map<std::string, int> seen;
  for (int i = 0; i < 1000; ++i) ++seen[std::to_string(i * 7919 % 101)];
  std::cout << std::regex_replace(seen.begin()->first, std::regex("0"), "zero") << seen.size();
}
'''


def programs(work):
    """(name, argv) of the installed programs, over files made in `work`."""
    lines = work / 'lines.txt'
    lines.write_text(''.join('%d %s\n' % (i * 7919 % 1000003, 'y' * (i % 60))
                             for i in range(300000)))
    source = work / 'program.cpp'
    source.write_text(CPLUSPLUS)
    compiler = shutil.which('g++-14') or shutil.which('c++') or 'g++-14'
    return [
        # Its warning of a fork with threads, which is the point here, names the process.
        ('python3', [sys.executable, '-W', 'ignore::DeprecationWarning', '-c', PYTHON]),
        ('sort', ['sort', '--parallel=8', '-S', '20M', '-n', str(lines)]),
        ('xz', ['xz', '-T4', '-1', '-c', str(lines)]),
        ('perl', ['perl', '-ne', '$s{$_ % 977} .= $_; END { print length $s{5}, "\n" }',
                  str(lines)]),
        ('git', ['git', '-C', str(pathlib.Path(__file__).parent), 'log', '--stat', '-20',
                 '--format=%H %s']),
        ('g++', [compiler, '-O2', '-S', '-o', '-', str(source)]),
    ]


def run(argv, shim=None):
    env = dict(os.environ, PYTHONMALLOC='malloc', LC_ALL='C')
    if shim:
        env['LD_PRELOAD'] = shim
    return subprocess.run(argv, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          stdin=subprocess.DEVNULL, timeout=TIME_LIMIT, check=False)


def main(argv):
    shim, binaries = str(pathlib.Path(argv[0]).resolve()), argv[1:]
    active = run([sys.executable, '-c', ACTIVE], shim)
    if active.stdout != b'shim\n':
        print('the shim is not active: %r %r' % (active.stdout, active.stderr))
        return 1
    failed = 0
    with tempfile.TemporaryDirectory() as directory:
        todo = [(name, call, True) for name, call in programs(pathlib.Path(directory))]
        todo += [(pathlib.Path(binary).name, [binary], False) for binary in binaries]
        for name, call, same_output in todo:
            if shutil.which(call[0]) is None:
                print('%s: not installed, skipped' % name)
                continue
            # Both runs at once: the compiler's pair is most of the test's time.
            with concurrent.futures.ThreadPoolExecutor(2) as pool:
                without, over = pool.map(lambda preload: run(call, preload), (None, shim))
            good = over.returncode == without.returncode and (
                over.stdout == without.stdout and over.stderr == without.stderr
                if same_output else over.returncode == 0)
            print('%s: %s' % (name, 'ok' if good else 'FAILED, status %d, without the shim %d' %
                              (over.returncode, without.returncode)))
            if not good:
                print(over.stderr.decode(errors='replace')[-2000:])
                failed += 1
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
