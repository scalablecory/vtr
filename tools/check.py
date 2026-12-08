#!/usr/bin/env python3
"""Build, test and lint with short, predictable output (for people and agents).

  tools/check.py build [-p PRESET] [TARGET ...]   build (configures the preset if needed)
  tools/check.py test  [-p PRESET] TEST [FILTER]  build what TEST needs, run it
  tools/check.py lint  [--fix] [--all] [FILE ...] clang-format + clang-tidy on changed files

Every step prints one status line, `[ok]` or `[FAIL]`. A failure adds a short excerpt (the
first distinct compiler errors, failed checks, or the tail of the output) and the path of
the full log under build/logs/. The exit status is 0 only if every step passed.

TEST is a ctest name (`ctest --preset P -N` lists them). FILTER is a test-case substring for
in-tree harness binaries (`netstack_test "zero window"`); it runs the binary directly.
The default preset is linux-gcc.
"""
import argparse
import difflib
import json
import os
import re
import shutil
import subprocess
import sys
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
LOGS = os.path.join(ROOT, 'build', 'logs')
SOURCE_DIRS = ('libraries/', 'drivers/', 'platforms/', 'tools/', 'examples/', 'tests/')
TIDY_DIRS = ('libraries/', 'drivers/')

ERROR_RX = re.compile(r'(\berror:|undefined reference|undefined symbol|^CMake Error)')
NOISE_RX = re.compile(r'(required from|In instantiation of|In file included from|'
                      r'In (member )?function|In constructor|In destructor|At global scope|'
                      r'^\s+\d+ \| |^\s+\| |^ninja: build stopped|^\[\d+/\d+\]|^FAILED: |'
                      r'^\s*/usr/bin/)')
CTEST_NOISE_RX = re.compile(r'(^\d+% tests passed|^Total Test time|^The following tests|'
                            r'^\s+\d+ - \S+ \(|^Errors while running CTest|^Test project|'
                            r'^\s*Start\s+\d+:|^\s*\d+/\d+ Test\s+#)')


def rel(line):
    return line.replace(ROOT + '/', '')


def log_path(name):
    os.makedirs(LOGS, exist_ok=True)
    return os.path.join(LOGS, re.sub(r'[^A-Za-z0-9_.-]+', '_', name) + '.log')


def run(cmd, log, timeout=None, env=None):
    """Runs cmd with output to `log`; returns (status, output, seconds)."""
    start = time.monotonic()
    with open(log, 'w') as f:
        f.write('$ ' + ' '.join(cmd) + '\n')
        f.flush()
        try:
            p = subprocess.run(cmd, cwd=ROOT, stdout=f, stderr=subprocess.STDOUT,
                               timeout=timeout, env=env)
            status = p.returncode
        except subprocess.TimeoutExpired:
            f.write('\ncheck.py: timed out after %s s\n' % timeout)
            status = 124
    with open(log, errors='replace') as f:
        out = f.read()
    return status, out, time.monotonic() - start


def report(ok, what, secs, log, excerpt=()):
    print('[%s] %s (%.1f s)' % ('ok' if ok else 'FAIL', what, secs))
    if not ok:
        for line in excerpt:
            print('    ' + line)
        print('    log: ' + os.path.relpath(log, ROOT))


def compiler_errors(out, limit=6):
    """The first `limit` distinct error lines, each with one line of useful context."""
    lines = out.splitlines()
    seen, picked = set(), []
    for i, line in enumerate(lines):
        if not ERROR_RX.search(line):
            continue
        key = re.sub(r'^\S+:\d+:\d+: ', '', line).strip()
        if key in seen:
            continue
        seen.add(key)
        picked.append(rel(line)[:300])
        for nxt in lines[i + 1:i + 4]:
            if not NOISE_RX.search(nxt) and not ERROR_RX.search(nxt) and nxt.strip():
                picked.append('  ' + rel(nxt.strip())[:200])
                break
        if len(seen) >= limit:
            picked.append('(more errors may follow; see the log)')
            break
    return picked or [rel(l)[:300] for l in lines[-15:]]


def ensure_configured(preset):
    if os.path.exists(os.path.join(ROOT, 'build', preset, 'build.ninja')):
        return True
    log = log_path(preset + '-configure')
    st, out, secs = run(['cmake', '--preset', preset], log)
    report(st == 0, 'configure ' + preset, secs, log, compiler_errors(out))
    return st == 0


def build(preset, targets):
    if not ensure_configured(preset):
        return False
    cmd = ['cmake', '--build', '--preset', preset]
    for t in targets:
        cmd += ['--target', t]
    log = log_path(preset + '-build')
    st, out, secs = run(cmd, log)
    what = 'build %s%s' % (preset, (' ' + ' '.join(targets)) if targets else '')
    report(st == 0, what, secs, log, compiler_errors(out))
    return st == 0


def ctest_info(preset, name):
    """(command list, properties dict) of ctest test `name`, or None."""
    p = subprocess.run(['ctest', '--preset', preset, '--show-only=json-v1'], cwd=ROOT,
                       capture_output=True, text=True)
    if p.returncode != 0:
        return None
    for t in json.loads(p.stdout).get('tests', []):
        if t['name'] == name:
            props = {pr['name']: pr['value'] for pr in t.get('properties', [])}
            return t.get('command', []), props
    return None


def test_names(preset):
    p = subprocess.run(['ctest', '--preset', preset, '--show-only=json-v1'], cwd=ROOT,
                       capture_output=True, text=True)
    if p.returncode != 0:
        return []
    return [t['name'] for t in json.loads(p.stdout).get('tests', [])]


def test_excerpt(out):
    """Failed checks (with their values), failed cases, sanitizer reports with a few stack
    frames, test-script failures; otherwise the tail of the output."""
    lines = [l for l in out.splitlines() if not CTEST_NOISE_RX.search(l)]
    keep = []
    i = 0
    while i < len(lines) and len(keep) < 30:
        l = lines[i]
        if 'check failed' in l:
            keep.append(l)
            if i + 1 < len(lines) and lines[i + 1].lstrip().startswith('values:'):
                keep.append(lines[i + 1])
                i += 1
        elif ('ERROR: AddressSanitizer' in l or 'WARNING: ThreadSanitizer' in l
              or 'ERROR: LeakSanitizer' in l):
            keep.append(l)
            keep += [s for s in lines[i + 1:i + 12] if re.match(r'\s+#\d', s)][:6]
        elif (l.startswith('FAILED:') or 'panic' in l or 'runtime error:' in l
              or l.startswith('M1 FAILED') or 'qemu_run:' in l or 'Timeout' in l):
            keep.append(l)
        i += 1
    summary = summary_line(out)
    if keep:
        return [rel(l)[:300] for l in keep + ([summary] if summary else [])]
    return [rel(l)[:300] for l in [l for l in lines if l.strip()][-15:]]


def summary_line(out):
    """The most specific summary: the harness's own line, then a script's, then ctest's."""
    lines = out.splitlines()
    for rx in (r'\d+ test\(s\), \d+ failed', r'replayed \d+|M1 \S+ ok', r'tests passed'):
        for line in reversed(lines):
            if re.search(rx, line):
                return line.strip()
    return ''


def cmd_build(args):
    return 0 if build(args.preset, args.targets) else 1


def cmd_test(args):
    preset = args.preset
    if not ensure_configured(preset):
        return 1
    info = ctest_info(preset, args.test)
    if info is None:
        names = test_names(preset)
        close = difflib.get_close_matches(args.test, names, n=5, cutoff=0.5) or \
            [n for n in names if args.test in n][:5]
        print('[FAIL] no ctest test named %r in %s%s' % (
            args.test, preset, ('; similar: ' + ', '.join(close)) if close else
            ' (list them with: ctest --preset %s -N)' % preset))
        return 1
    command, props = info
    exe = command[0] if command else ''
    build_dir = os.path.join(ROOT, 'build', preset)
    is_binary = exe.startswith(build_dir) and not exe.endswith('.py')
    # A test binary's target has its name; script tests (QEMU, netns) need the whole tree.
    if not build(preset, [os.path.basename(exe)] if is_binary else []):
        return 1
    timeout = float(props.get('TIMEOUT', 600)) * 2
    log = log_path('%s-test-%s' % (preset, args.test))
    if args.filter is not None:
        if not is_binary:
            print('[FAIL] %s is not a test binary; FILTER only applies to harness tests'
                  % args.test)
            return 1
        cmd = [exe, args.filter]
    else:
        cmd = ['ctest', '--preset', preset, '-R', '^%s$' % re.escape(args.test),
               '--output-on-failure']
    env = None
    if is_binary and args.filter is not None and props.get('ENVIRONMENT'):
        env = dict(os.environ)
        for kv in props['ENVIRONMENT']:
            k, _, v = kv.partition('=')
            env[k] = v
    st, out, secs = run(cmd, log, timeout=timeout, env=env)
    what = 'test %s %s%s' % (preset, args.test,
                             (' "%s"' % args.filter) if args.filter is not None else '')
    if st == 0:
        s = summary_line(out)
        if args.filter is not None and re.search(r'\b0 test\(s\)', s):
            report(False, what, secs, log, ['no test case matches the filter'])
            return 1
        report(True, what + (': ' + s if s else ''), secs, log)
        return 0
    report(False, what, secs, log, test_excerpt(out))
    return 1


def changed_files(base=None):
    """Files changed against HEAD (and untracked ones), or since `base` when given (CI: the
    commit before a push, or a pull request's base)."""
    def git(*a):
        return subprocess.run(['git'] + list(a), cwd=ROOT, capture_output=True,
                              text=True).stdout.split()
    if base:
        files = set(git('diff', '--name-only', base + '...HEAD'))
    else:
        files = set(git('diff', '--name-only', 'HEAD')) | set(
            git('ls-files', '--others', '--exclude-standard'))
    return sorted(f for f in files if os.path.exists(os.path.join(ROOT, f)))


def all_sources():
    out = subprocess.run(['git', 'ls-files', '*.cpp', '*.hpp'], cwd=ROOT, capture_output=True,
                         text=True).stdout.split()
    return out


def tidy_units(files):
    """The .cpp files to run clang-tidy on: changed ones, plus every .cpp of a library whose
    header changed (headers are checked through the files that include them)."""
    units = set()
    for f in files:
        if not f.startswith(TIDY_DIRS):
            continue
        if f.endswith('.cpp'):
            units.add(f)
        elif f.endswith('.hpp'):
            lib = '/'.join(f.split('/')[:2]) + '/'
            units.update(s for s in all_sources() if s.startswith(lib) and s.endswith('.cpp'))
    return sorted(units)


def cmd_lint(args):
    files = args.files or (all_sources() if args.all else changed_files(args.base))
    files = [f for f in files if f.endswith(('.cpp', '.hpp')) and f.startswith(SOURCE_DIRS)]
    if not files:
        print('[ok] lint: no changed C++ sources')
        return 0
    ok = True
    log = log_path('lint-format')
    if args.fix:
        st, out, secs = run(['clang-format-20', '-i'] + files, log)
        report(st == 0, 'format --fix (%d files)' % len(files), secs, log, out.splitlines()[-10:])
    else:
        st, out, secs = run(['clang-format-20', '--dry-run', '--Werror'] + files, log)
        bad = sorted({m.group(1) for m in re.finditer(r'^(\S+):\d+:\d+: error', out, re.M)})
        excerpt = ['needs formatting: ' + os.path.relpath(b, ROOT) for b in bad[:20]]
        if bad:
            excerpt.append('fix with: tools/check.py lint --fix')
        report(st == 0, 'format (%d files)' % len(files), secs, log, excerpt)
    ok &= st == 0

    units = tidy_units(files)
    if units:
        if not ensure_configured('linux-clang'):
            return 1
        log = log_path('lint-tidy')
        st, out, secs = run(['clang-tidy-20', '-p', 'build/linux-clang', '--quiet'] + units, log)
        warn = re.compile(r'^(\S+:\d+:\d+): (warning|error): (.*)$')
        hits, seen = [], set()
        for line in out.splitlines():
            m = warn.match(line)
            if m and m.group(0) not in seen:
                seen.add(m.group(0))
                hits.append(os.path.relpath(m.group(1), ROOT) + ': ' + m.group(3))
        failed = st != 0 or bool(hits)
        excerpt = hits[:15] + (['(%d more)' % (len(hits) - 15)] if len(hits) > 15 else [])
        report(not failed, 'tidy (%d translation units)' % len(units), secs, log,
               excerpt or out.splitlines()[-10:])
        ok &= not failed
    return 0 if ok else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    sub = ap.add_subparsers(dest='cmd', required=True)
    b = sub.add_parser('build')
    b.add_argument('-p', '--preset', default='linux-gcc')
    b.add_argument('targets', nargs='*')
    t = sub.add_parser('test')
    t.add_argument('-p', '--preset', default='linux-gcc')
    t.add_argument('test')
    t.add_argument('filter', nargs='?')
    lint = sub.add_parser('lint')
    lint.add_argument('--fix', action='store_true', help='rewrite files with clang-format')
    lint.add_argument('--all', action='store_true', help='every source, not just changed ones')
    lint.add_argument('--base', help='lint files changed since this commit (CI)')
    lint.add_argument('files', nargs='*')
    args = ap.parse_args()
    if not shutil.which('cmake'):
        sys.exit('check.py: cmake not found')
    return {'build': cmd_build, 'test': cmd_test, 'lint': cmd_lint}[args.cmd](args)


if __name__ == '__main__':
    sys.exit(main())
