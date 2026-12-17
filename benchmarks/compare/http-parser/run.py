#!/usr/bin/env python3
"""HTTP request parsing: vtr against picohttpparser and llhttp (decision 0030).

Fetches each alternative at its pinned revision into build/compare/ (never into the
tree), compiles compare.cpp with vtr's parser and theirs at the same flags (-O2, g++-14),
and runs it RUNS times; prints each run and writes them to build/compare/http-parser.txt.

Usage: run.py [--runs N] [--iterations N]
"""
import argparse
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(ROOT, 'build', 'compare')
CXX = '/usr/bin/g++-14'
CC = '/usr/bin/gcc-14'

PINS = {
    # repository, revision (a commit; llhttp's release/ tags carry the generated C)
    'picohttpparser': ('https://github.com/h2o/picohttpparser',
                       'dd573d8fa9264c646a400e96ce9f07dea6f156e4'),
    'llhttp': ('https://github.com/nodejs/llhttp', '610a87d755f6bae466cd871c2ba97574ccac5483'),
}


def fetch(name):
    url, rev = PINS[name]
    d = os.path.join(OUT, 'src', name)
    if not os.path.isdir(os.path.join(d, '.git')):
        os.makedirs(d, exist_ok=True)
        subprocess.run(['git', 'init', '-q', d], check=True)
        subprocess.run(['git', '-C', d, 'fetch', '-q', '--depth', '1', url, rev], check=True)
        subprocess.run(['git', '-C', d, 'checkout', '-q', 'FETCH_HEAD'], check=True)
    return d


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--runs', type=int, default=5)
    ap.add_argument('--iterations', type=int, default=1_000_000)
    a = ap.parse_args()
    pico = fetch('picohttpparser')
    ll = fetch('llhttp')
    exe = os.path.join(OUT, 'http_parser_compare')
    objs = []
    for src, inc in ((os.path.join(pico, 'picohttpparser.c'), pico),
                     (os.path.join(ll, 'src', 'llhttp.c'), os.path.join(ll, 'include')),
                     (os.path.join(ll, 'src', 'api.c'), os.path.join(ll, 'include')),
                     (os.path.join(ll, 'src', 'http.c'), os.path.join(ll, 'include'))):
        o = os.path.join(OUT, os.path.basename(src) + '.o')
        subprocess.run([CC, '-O2', '-march=native', '-c', src, '-I', inc, '-o', o], check=True)
        objs.append(o)
    # The parser, the arena its entries come from (whose slow path reaches the hosted heap),
    # and the headers they include.
    components = ['libraries/net/http', 'libraries/core/arena', 'libraries/core/allocators',
                  'libraries/core/core', 'libraries/core/charconv', 'libraries/core/buffer',
                  'libraries/core/pools', 'hal/linux/allocators-hosted']
    includes = []
    for c in components:
        includes += ['-I', os.path.join(ROOT, c, 'include')]
    sources = [os.path.join(ROOT, s) for s in (
        'libraries/net/http/src/parser.cpp', 'libraries/core/arena/src/arena.cpp',
        'hal/linux/allocators-hosted/src/system_chunks.cpp')]
    subprocess.run([CXX, '-std=c++23', '-O2', '-march=native', os.path.join(HERE, 'compare.cpp')]
                   + sources + includes + ['-I', pico, '-I', os.path.join(ll, 'include')] + objs +
                   ['-o', exe], check=True)
    with open(os.path.join(OUT, 'http-parser.txt'), 'w') as log:
        for name, (url, rev) in PINS.items():
            log.write('%s %s %s\n' % (name, url, rev))
        for r in range(a.runs):
            out = subprocess.run([exe, str(a.iterations)], capture_output=True, text=True,
                                 check=True).stdout
            print('run %d\n%s' % (r + 1, out), end='')
            log.write('run %d\n%s' % (r + 1, out))
    return 0


if __name__ == '__main__':
    sys.exit(main())
