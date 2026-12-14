#!/usr/bin/env python3
"""Compile-time cost of route_gen.hpp's router against the number of routes.

    python3 research/web-minimal-api/scale.py OUTDIR [N ...]   (default N: 10 50 200)

For each N, writes OUTDIR/routes_N.cpp: N routes in groups of four shapes under a distinct
first literal ("GET /gK", "GET /gK/{id:u32}", "PUT /gK/{id:u32}",
"GET /gK/{id:u32}/x/{name:str}") and one call of the dispatcher. It then compiles each
(-std=c++23 -O2 -c) with GCC 14 and Clang 20 and prints the wall time, the object's text
size and the least of DEPTHS at which -ftemplate-depth still compiles it (the defaults
are 900 for GCC and 1024 for Clang). OUTDIR should be a scratch directory: nothing here
is kept.
"""
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
COMPILERS = {'gcc': '/usr/bin/g++-14', 'clang': '/usr/bin/clang++-20'}
SHAPES = ['GET /g{k}', 'GET /g{k}/{{id:u32}}', 'PUT /g{k}/{{id:u32}}',
          'GET /g{k}/{{id:u32}}/x/{{name:str}}']
HANDLERS = ['h0', 'h1', 'h1', 'h2']
DEPTHS = [16, 20, 24, 28, 32]


def source(n):
    routes = []
    for i in range(n):
        shape = i % 4
        routes.append('gen::route<"%s", %s>' % (SHAPES[shape].format(k=i // 4), HANDLERS[shape]))
    return '\n'.join([
        '#include "%s"' % os.path.join(HERE, 'route_gen.hpp'),
        'int h0();',
        'int h1(std::uint32_t);',
        'int h2(std::uint32_t, std::string_view);',
        'using table = gen::router<%s>;' % ',\n    '.join(routes),
        'int run(const gen::request& r) { return table::dispatch(r).status; }',
        '',
    ])


def compile_once(cxx, path, extra=()):
    obj = path[:-4] + '.o'
    start = time.monotonic()
    proc = subprocess.run([cxx, '-std=c++23', '-O2', '-c', path, '-o', obj, *extra],
                          capture_output=True, text=True)
    seconds = time.monotonic() - start
    text = 0
    if proc.returncode == 0:
        out = subprocess.run(['size', '-A', obj], capture_output=True, text=True).stdout
        for line in out.splitlines():
            parts = line.split()
            if parts and parts[0].startswith('.text'):
                text += int(parts[1])
    return proc.returncode == 0, seconds, text, proc.stderr


def main():
    outdir = sys.argv[1]
    counts = [int(a) for a in sys.argv[2:]] or [10, 50, 200]
    os.makedirs(outdir, exist_ok=True)
    for n in counts:
        path = os.path.join(outdir, 'routes_%d.cpp' % n)
        with open(path, 'w') as f:
            f.write(source(n))
        for name, cxx in COMPILERS.items():
            ok, seconds, text, err = compile_once(cxx, path)
            depth = next((d for d in DEPTHS
                          if compile_once(cxx, path, ['-ftemplate-depth=%d' % d])[0]), None)
            first_error = next((l for l in err.splitlines() if 'error' in l), '')
            print('%4d routes %-5s %s %6.2f s  .text %7d B  least depth tried that compiles: %s %s'
                  % (n, name, 'ok  ' if ok else 'FAIL', seconds, text, depth, first_error[:120]))


if __name__ == '__main__':
    main()
