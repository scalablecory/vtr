#!/usr/bin/env python3
"""Compile one translation unit of a no-OS preset four ways and report its sections.

    measure_tu.py BUILD_DIR SOURCE_SUBSTRING [--root ROOT] [--out DIR] [--nth N]

Takes the TU's command from BUILD_DIR/compile_commands.json (a configured preset, such as
build/kvm-x86_64), points its sources at ROOT (default: this checkout), drops -g, -Werror
and the module map, and compiles it as:

  base  the preset's flags (-fno-exceptions -fno-rtti, no unwind tables)
  rtti  base with -frtti
  eh    base with -fexceptions (and unwind tables, which -fexceptions needs)
  both  -fexceptions -frtti

It prints, per variant, the bytes of code (.text*), unwind and exception tables
(.eh_frame, .gcc_except_table, .ARM.exidx, .ARM.extab), read-only data (.rodata*,
.data.rel.ro*, .srodata*), the type_info objects and names (_ZTI, _ZTS symbols) and the
undefined runtime symbols (__cxa_*, _Unwind_*, __gxx_personality_v0, __aeabi_unwind_*,
vtables of __cxxabiv1 classes). Object sizes, before linking: --gc-sections can drop
some of it in an image. Nothing is written outside --out.
"""
import argparse
import json
import os
import re
import shlex
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))

def _main_checkout():
    # The checkout whose build/ holds the configured presets: the main worktree of this
    # repository (the parent of git's common directory), or ROOT outside git.
    try:
        common = subprocess.run(['git', '-C', ROOT, 'rev-parse', '--path-format=absolute',
                                 '--git-common-dir'], capture_output=True, text=True,
                                check=True).stdout.strip()
        return os.path.dirname(common) + '/'
    except (OSError, subprocess.CalledProcessError):
        return ROOT + '/'


MAIN = os.environ.get('VTR_MAIN_CHECKOUT', _main_checkout())
READELF = '/usr/bin/llvm-readelf-20'
NM = '/usr/bin/llvm-nm-20'

DROP = {'-g', '-Werror', '-fno-exceptions', '-fno-rtti', '-fno-asynchronous-unwind-tables',
        '-fno-unwind-tables'}
VARIANTS = {
    'base': ['-fno-exceptions', '-fno-rtti', '-fno-asynchronous-unwind-tables'],
    'rtti': ['-fno-exceptions', '-frtti', '-fno-asynchronous-unwind-tables'],
    'eh': ['-fexceptions', '-fno-rtti'],
    'both': ['-fexceptions', '-frtti'],
}
RUNTIME = re.compile(r'^(__cxa_|_Unwind_|__gxx_personality|__aeabi_unwind|_ZTVN10__cxxabiv1|'
                     r'__gcc_personality|_ZSt9terminate|_ZSt17__throw|_ZSt19__throw|'
                     r'_ZSt20__throw|_ZSt21__throw|_ZSt24__throw|_ZSt25__throw|_ZSt16__throw)')


def command(build, needle, nth):
    db = json.load(open(os.path.join(build, 'compile_commands.json')))
    hits = [e for e in db if needle in e['file']]
    if len(hits) <= nth:
        sys.exit('measure_tu: no TU matching %r in %s' % (needle, build))
    e = hits[nth]
    args = e.get('arguments') or shlex.split(e['command'])
    return e['directory'], args


def rewrite(args, root):
    out = []
    skip = False
    for a in args:
        if skip:
            skip = False
            continue
        if a == '-o':
            skip = True
            continue
        if a.startswith('@') or a in DROP:
            continue
        if MAIN in a and '/build/' not in a:
            a = a.replace(MAIN, root.rstrip('/') + '/')
        out.append(a)
    return out


def sections(obj):
    text = eh = ro = 0
    rows = subprocess.run([READELF, '-S', '-W', obj], capture_output=True, text=True,
                          check=True).stdout.splitlines()
    for r in rows:
        m = re.match(r'\s*\[\s*\d+\]\s+(\S+)\s+(\S+)\s+[0-9a-f]+\s+[0-9a-f]+\s+([0-9a-f]+)', r)
        if not m:
            continue
        name, typ, size = m.group(1), m.group(2), int(m.group(3), 16)
        if typ in ('RELA', 'REL', 'ARM_EXIDX') and not name.startswith('.ARM.exidx'):
            continue
        if name.startswith('.rel'):
            continue
        if name.startswith('.text'):
            text += size
        elif name.startswith(('.eh_frame', '.gcc_except_table', '.ARM.exidx', '.ARM.extab')):
            eh += size
        elif name.startswith(('.rodata', '.data.rel.ro', '.srodata')):
            ro += size
    return text, eh, ro


def symbols(obj):
    rows = subprocess.run([NM, '-S', '--defined-only', obj], capture_output=True, text=True,
                          check=True).stdout.splitlines()
    ti = 0
    for r in rows:
        p = r.split()
        if len(p) == 4 and p[3].startswith(('_ZTI', '_ZTS')):
            ti += int(p[1], 16)
    und = subprocess.run([NM, '-u', obj], capture_output=True, text=True,
                         check=True).stdout.split()
    rt = sorted({u for u in und if RUNTIME.match(u)})
    return ti, rt


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('build')
    ap.add_argument('source')
    ap.add_argument('--root', default=ROOT)
    ap.add_argument('--out', default=os.path.join(ROOT, 'build', 'eh-probe'))
    ap.add_argument('--nth', type=int, default=0)
    ap.add_argument('--show-undefined', action='store_true')
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    cwd, args = command(a.build, a.source, a.nth)
    args = rewrite(args, a.root)
    stem = os.path.basename(a.build.rstrip('/')) + '-' + re.sub(r'\W', '_', a.source)
    print('%-5s %8s %8s %8s %8s  %s' % ('', 'text', 'eh', 'rodata', 'typeinfo', 'runtime refs'))
    for v, flags in VARIANTS.items():
        obj = os.path.join(a.out, '%s-%s.o' % (stem, v))
        cmd = args[:-2] + flags + ['-o', obj] + args[-2:]
        r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
        if r.returncode:
            print('%-5s compile failed:\n%s' % (v, r.stderr[-3000:]))
            continue
        text, eh, ro = sections(obj)
        ti, rt = symbols(obj)
        print('%-5s %8d %8d %8d %8d  %d' % (v, text, eh, ro, ti, len(rt)))
        if a.show_undefined and rt:
            print('      ' + ' '.join(rt))


if __name__ == '__main__':
    main()
