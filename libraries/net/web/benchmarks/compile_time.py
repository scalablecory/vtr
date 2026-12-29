#!/usr/bin/env python3
"""Compile time and code size of a web router against the number of its routes.

    libraries/net/web/benchmarks/compile_time.py OUTDIR [N ...]   (default N: 1 10 50 200)

For each N, writes OUTDIR/routes_N.cpp: N routes in groups of four shapes under a distinct
first literal (GET /gK, GET /gK/{id}, PUT /gK/{id}, GET /gK/{id}/x/{name}; id a
std::uint32_t, name a std::string_view), the shapes of research/web-minimal-api/scale.py,
and one function that calls the router. It compiles each (-std=c++23 -O2 -c, the include
directories of every component) with GCC 14 and Clang 20, the best of --runs, and prints
the wall time, the time over N = 1 (what the routes cost beyond the headers), and the
object's .text size. OUTDIR is a scratch directory: nothing there is kept.
"""
import argparse
import glob
import os
import subprocess
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..',
                                    '..', '..'))
COMPILERS = {'gcc': '/usr/bin/g++-14', 'clang': '/usr/bin/clang++-20'}
SHAPES = [('web::get<"/g{k}", h0>'), ('web::get<"/g{k}/{{id}}", h1>'),
          ('web::put<"/g{k}/{{id}}", h1>'), ('web::get<"/g{k}/{{id}}/x/{{name}}", h2>')]


def includes():
    dirs = sorted(glob.glob(os.path.join(ROOT, 'libraries', '*', '*', 'include')))
    return ['-I' + d for d in dirs]


def source(n, alias, filters=0):
    routes = [SHAPES[i % 4].format(k=i // 4) for i in range(n)]
    if filters:
        routes = ['web::group<"", %s>' % ',\n    '.join(
            ['web::filter<finds<%d>>' % f for f in range(filters)] + routes)]
    table = ('using table = web::routes<%s>;' if alias else
             'struct table : web::routes<%s> {};') % ',\n    '.join(routes)
    return '\n'.join([
        '#include <vtr/web/router.hpp>',
        'namespace web = vtr::web;',
        'std::string_view h0();',
        'std::string_view h1(std::uint32_t);',
        'std::string_view h2(std::uint32_t, std::string_view);',
        'template <int N> struct found { int id = N; };',
        'template <int N> web::result<found<N>, web::unauthorized_t<"Bearer">>',
        'finds(web::field<"authorization">);',
        table,
        'void run(web::router<table>& r, const vtr::http::request& rq, vtr::http::response& rs) {',
        '  r(rq, rs);',
        '}',
        '',
    ])


def compile_once(cxx, path):
    obj = path[:-4] + '.o'
    start = time.monotonic()
    proc = subprocess.run([cxx, '-std=c++23', '-O2', '-c', path, '-o', obj, *includes()],
                          capture_output=True, text=True)
    seconds = time.monotonic() - start
    text = 0
    if proc.returncode == 0:
        out = subprocess.run(['size', '-A', obj], capture_output=True, text=True).stdout
        for line in out.splitlines():
            parts = line.split()
            if parts and parts[0].startswith('.text'):
                text += int(parts[1])
    first_error = next((l for l in proc.stderr.splitlines() if 'error' in l), '')
    return proc.returncode == 0, seconds, text, first_error


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('outdir')
    ap.add_argument('counts', nargs='*', type=int)
    ap.add_argument('--runs', type=int, default=3)
    ap.add_argument('--alias', action='store_true',
                    help='name the table with `using` instead of a derived struct')
    ap.add_argument('--filters', type=int, default=0,
                    help='put all routes into one group behind this many filters')
    args = ap.parse_args()
    counts = args.counts or [1, 10, 50, 200]
    os.makedirs(args.outdir, exist_ok=True)
    base = {}
    for n in counts:
        path = os.path.join(args.outdir, 'routes_%d.cpp' % n)
        with open(path, 'w') as f:
            f.write(source(n, args.alias, args.filters))
        for name, cxx in COMPILERS.items():
            runs = [compile_once(cxx, path) for _ in range(args.runs)]
            ok = all(r[0] for r in runs)
            seconds = min(r[1] for r in runs)
            base.setdefault(name, seconds)
            print('%4d routes %-5s %s %6.2f s (+%5.2f s over %d)  .text %7d B %s'
                  % (n, name, 'ok  ' if ok else 'FAIL', seconds, seconds - base[name], counts[0],
                     runs[0][2], runs[0][3][:120]))


if __name__ == '__main__':
    main()
