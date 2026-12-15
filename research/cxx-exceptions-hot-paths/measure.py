#!/usr/bin/env python3
"""Measure the hot paths of research/cxx-exceptions-hot-paths.md, errors as values against
errors as exceptions, on the four no-OS targets.

    measure.py [--target x86_64,aarch64,cortex-m33,rv32] [--build B] [--out DIR] [--keep-logs]

Per target it takes the preset's exact compile command (B/<preset>/compile_commands.json,
default B: the main checkout's build/) for the tree's translation units, and compiles:

  rc   the tree's parser.cpp, hpack.cpp, tcp.cpp, tcp_input.cpp as they are, and
       callers.cpp, chain.cpp, driver.cpp with -DVARIANT_RC, all with the preset's flags
  tab  the same tree units with -fexceptions: what tables alone cost when nothing changes
  eh   http_head_eh.cpp, hpack_eh.cpp, tcp_parse_eh.cpp (and the tree's hpack.cpp for
       the dynamic table), callers.cpp, chain.cpp, driver.cpp with -DVARIANT_EH, all with
       the preset's flags and -fexceptions

It prints the code bytes of each hot function, the unwind (.eh_frame FDE or .ARM.exidx)
and exception-table (LSDA: .gcc_except_table or .ARM.extab) bytes attributed to it, then
links driver.cpp both ways against the toolchain's stock runtime (as
../cxx-exceptions-rtti-noos/run_link.py does), runs it, and counts the instructions each
case executes under qemu-user (-one-insn-per-tb -d exec,nochain: one log line per
instruction), steady state: (two operations) - (one operation) between probe_mark calls.
Nothing is written outside --out.
"""
import argparse
import collections
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
PRIOR = os.path.join(HERE, '..', 'cxx-exceptions-rtti-noos')
sys.path.insert(0, PRIOR)
import measure_tu  # noqa: E402  (the preset command, rewritten to this checkout)
import run_link  # noqa: E402  (the per-target link line and stock runtime)

READELF = '/usr/bin/llvm-readelf-20'
NM = '/usr/bin/llvm-nm-20'
DWARFDUMP = '/usr/bin/llvm-dwarfdump-20'
CXXFILT = '/usr/bin/llvm-cxxfilt-20'

PRESET = {'x86_64': 'kvm-x86_64', 'aarch64': 'qemu-aarch64', 'cortex-m33': 'qemu-cortex-m',
          'rv32': 'qemu-riscv32'}
QEMU = {'x86_64': ['/usr/bin/qemu-x86_64']}
TREE = {'parser': 'http/src/parser.cpp', 'hpack': 'http2/src/hpack.cpp',
        'tcp': 'tcp/src/tcp.cpp', 'tcp_input': 'tcp/src/tcp_input.cpp'}
EH_ON = ['-fexceptions', '-fno-rtti']
RC_ON = ['-fno-exceptions', '-fno-rtti', '-fno-asynchronous-unwind-tables', '-fno-unwind-tables']

# The hot functions of each path, by demangled-name regex, per variant. Helpers the
# compiler kept out of line are listed with what calls them; `fail` is the shared throw.
PATHS = collections.OrderedDict([
    ('http head', dict(
        rc=[('parser', r'^vtr::http::head_parser::(feed|parse|too_large)\(|'
                       r'each_list_item<vtr::http::head_parser::parse|'
                       r'^vtr::http::\(anonymous namespace\)::(trim_ows|parse_decimal|valid_host)')],
        eh=[('http_head_eh', r'^vtr::http::eh_proto::')],
        caller=r'^probe::serve_head\(')),
    ('hpack decode', dict(
        rc=[('hpack', r'^vtr::http2::hpack::(huffman_decode|decoder::decode)\('),
            ('hpack', r'^vtr::http2::hpack::\(anonymous namespace\)::(read_string|decode_string)')],
        eh=[('hpack_eh', r'^vtr::http2::hpack::eh_proto::')],
        caller=r'^probe::on_block\(')),
    ('tcp parse', dict(
        rc=[('tcp', r'^vtr::tcp::[a-z0-9_]+::parse\(')],
        eh=[('tcp_parse_eh', r'^vtr::tcp::eh_proto::')],
        caller=r'^probe::tcp_input\(')),
    ('tcp on_segment', dict(
        rc=[('tcp_input', r'^vtr::tcp::')],
        eh=[('tcp_input', r'^vtr::tcp::')],  # unchanged source, built -fexceptions
        caller=None)),
    ('sync chain x4', dict(
        rc=[('chain', r'^probe::(\(anonymous namespace\)::s_|sync_top)')],
        eh=[('chain', r'^probe::(\(anonymous namespace\)::s_|sync_top)')],
        caller=None)),
    ('coro chain x4', dict(
        rc=[('chain', r'^probe::(\(anonymous namespace\)::(c_|task)|coro_top)')],
        eh=[('chain', r'^probe::(\(anonymous namespace\)::(c_|task)|coro_top)')],
        caller=None)),
])

# driver.cpp's run_case ids.
CASES = [(1, 'http head', 'ok'), (2, 'http head', 'error, late'),
         (3, 'http head', 'error, early'), (4, 'hpack decode', 'ok'),
         (5, 'hpack decode', 'error, in huffman'), (6, 'tcp parse', 'ok'),
         (7, 'tcp parse', 'bad checksum'), (8, 'sync chain x4', 'ok'),
         (9, 'sync chain x4', 'error at leaf'), (10, 'coro chain x4', 'ok'),
         (11, 'coro chain x4', 'error at leaf')]


def sh(cmd, cwd=None):
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if r.returncode:
        sys.exit('failed: %s\n%s' % (' '.join(cmd), r.stderr[-4000:]))
    return r.stdout


def demangle(names):
    out = sh([CXXFILT] + list(names)).splitlines()
    return dict(zip(names, out))


def base_command(build, tu):
    cwd, args = measure_tu.command(build, tu, 0)
    args = measure_tu.rewrite(args, ROOT)
    # args ends with -c SOURCE; the -I and -D of the unit are kept.
    return cwd, args[:-2]


def compile_unit(cwd, base, extra, src, obj):
    sh(base + extra + ['-o', obj, '-c', src], cwd=cwd)
    return obj


def functions(obj):
    """{mangled: (demangled, code bytes, section)} for the object's functions."""
    secs = {}
    for r in sh([READELF, '-S', '-W', obj]).splitlines():
        m = re.match(r'\s*\[\s*(\d+)\]\s+(\S+)\s+(\S+)\s+[0-9a-f]+\s+[0-9a-f]+\s+([0-9a-f]+)', r)
        if m:
            secs[int(m.group(1))] = (m.group(2), int(m.group(4), 16))
    out = {}
    for r in sh([READELF, '-s', '-W', obj]).splitlines():
        p = r.split()
        if len(p) >= 8 and p[3] == 'FUNC' and p[6].isdigit():
            out[p[7]] = int(p[2]) if not p[2].startswith('0x') else int(p[2], 16)
    dm = demangle(list(out)) if out else {}
    return {k: (dm[k], v) for k, v in out.items()}


def code_key(section):
    """The function a code section holds: '.text.' + mangled name. GCC moves cold parts
    (and the throw paths) to .text.unlikely.<name>; they count with the function."""
    for p in ('.text.unlikely.', '.text.startup.', '.text.hot.'):
        if section.startswith(p):
            return '.text.' + section[len(p):]
    return section


def tables(obj):
    """{'.text.' + function: [unwind bytes, lsda bytes]} for the object."""
    secs = {}
    for r in sh([READELF, '-S', '-W', obj]).splitlines():
        m = re.match(r'\s*\[\s*(\d+)\]\s+(\S+)\s+(\S+)\s+[0-9a-f]+\s+[0-9a-f]+\s+([0-9a-f]+)', r)
        if m:
            secs[int(m.group(1))] = (m.group(2), int(m.group(4), 16))
    res = collections.defaultdict(lambda: [0, 0])
    for name, size in secs.values():
        if name.startswith('.ARM.exidx.'):
            res[code_key(name[len('.ARM.exidx'):])][0] += size
        elif name.startswith('.ARM.extab.'):
            res[code_key(name[len('.ARM.extab'):])][1] += size
        elif name.startswith('.gcc_except_table.'):
            res[code_key('.text.' + name[len('.gcc_except_table.'):])][1] += size
    if any(n == '.eh_frame' for n, _ in secs.values()):
        # FDE offsets and lengths; the relocation at each FDE's pc_begin (offset + 8)
        # names a symbol, whose section is the function's.
        fdes = {}
        for line in sh([DWARFDUMP, '--eh-frame', obj]).splitlines():
            m = re.match(r'^([0-9a-f]{8}) ([0-9a-f]{8,16}) [0-9a-f]{8} FDE', line)
            if m:
                fdes[int(m.group(1), 16)] = int(m.group(2), 16) + 4
        symsec = {}
        for r in sh([READELF, '-s', '-W', obj]).splitlines():
            p = r.split()
            if len(p) >= 7 and p[0].rstrip(':').isdigit() and p[6].isdigit():
                symsec[int(p[0].rstrip(':'))] = int(p[6])
        wide = '64' in sh([READELF, '-h', obj]).split('Class:')[1].split('\n')[0]
        rel = {}
        cur = None
        for line in sh([READELF, '-r', '-W', obj]).splitlines():
            m = re.match(r"Relocation section '\.rela?(\S+)'", line)
            if m:
                cur = m.group(1)
                continue
            p = line.split()
            if cur == '.eh_frame' and len(p) >= 3 and re.match(r'^[0-9a-f]+$', p[0]):
                info = int(p[1], 16)
                rel.setdefault(int(p[0], 16), info >> 32 if wide else info >> 8)
        for off, size in fdes.items():
            sec = secs.get(symsec.get(rel.get(off + 8, -1), -1), ('?', 0))[0]
            res[code_key(sec)][0] += size
    return res


def path_sizes(objs, which, specs):
    """Code, unwind and LSDA bytes of the functions matching specs."""
    code = unwind = lsda = 0
    names = []
    for unit, rx in specs:
        obj = objs[which][unit]
        fn = functions(obj)
        tb = tables(obj)
        for mangled, (dem, size) in sorted(fn.items()):
            if re.search(rx, dem):
                code += size
                u, l = tb.get('.text.' + mangled, (0, 0))
                unwind += u
                lsda += l
                names.append(dem.split('(')[0])
    return code, unwind, lsda, names


def count_instructions(cmd, log):
    subprocess.run(cmd[:1] + ['-one-insn-per-tb', '-d', 'exec,nochain', '-D', log] + cmd[1:],
                   capture_output=True)
    segs = collections.OrderedDict()
    n = 0
    prev = None
    marks = []
    with open(log, errors='replace') as f:
        for line in f:
            if not line.startswith('Trace'):
                continue
            sym = line.rstrip().rsplit(' ', 1)[-1]
            if sym == 'probe_mark' and prev != 'probe_mark':
                marks.append(n)
            prev = sym
            n += 1
    # Four marks per case: first operation, one, two. Steady state = two - one; the
    # first operation's one-time work = first - one.
    for i, (cid, _, _) in enumerate(CASES):
        a, b, c, d = marks[4 * i:4 * i + 4]
        segs[cid] = ((d - c) - (c - b), (b - a) - (c - b))
    return segs


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--target', default=','.join(PRESET))
    ap.add_argument('--build', default=os.path.join(measure_tu.MAIN, 'build'))
    ap.add_argument('--out', default=os.path.join(ROOT, 'build', 'eh-hot'))
    ap.add_argument('--keep-logs', action='store_true')
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    for t in a.target.split(','):
        build = os.path.join(a.build, PRESET[t])
        cfg = run_link.TARGETS[t]
        o = lambda n: os.path.join(a.out, '%s-%s.o' % (t, n))  # noqa: E731
        cmds = {k: base_command(build, v) for k, v in TREE.items()}
        # callers, chain and driver see the include directories of all three libraries.
        cwd = cmds['tcp'][0]
        incs = []
        for k in ('parser', 'hpack', 'tcp'):
            incs += [x for x in cmds[k][1] if x.startswith('-I') and x not in incs]
        probe_base = [x for x in cmds['hpack'][1] if not x.startswith('-I')] + incs
        objs = {'rc': {}, 'tab': {}, 'eh': {}}
        for k, (c, b) in cmds.items():
            src = os.path.join(ROOT, 'libraries', 'net', TREE[k])
            objs['rc'][k] = compile_unit(c, b, RC_ON, src, o('rc-' + k))
            objs['tab'][k] = compile_unit(c, b, EH_ON, src, o('tab-' + k))
        objs['eh']['tcp_input'] = objs['tab']['tcp_input']
        objs['eh']['hpack_tree'] = objs['tab']['hpack']
        for k, ref in (('http_head_eh', 'parser'), ('hpack_eh', 'hpack'),
                       ('tcp_parse_eh', 'tcp')):
            c, b = cmds[ref]
            objs['eh'][k] = compile_unit(c, b + ['-I' + HERE], EH_ON,
                                         os.path.join(HERE, k + '.cpp'), o('eh-' + k))
        for k in ('callers', 'chain', 'driver'):
            for v, fl in (('rc', RC_ON + ['-DVARIANT_RC']), ('eh', EH_ON + ['-DVARIANT_EH'])):
                extra = fl + (['-DPROBE_REGISTER_FRAMES'] if t == 'rv32' and v == 'eh' else [])
                objs[v][k] = compile_unit(cwd, probe_base + ['-I' + HERE], extra,
                                          os.path.join(HERE, k + '.cpp'), o(v + '-' + k))

        print('== %s (%s)' % (t, PRESET[t]))
        print('%-15s %-6s %6s %6s %6s %6s  %s' % ('path', 'var', 'code', 'unwind', 'lsda',
                                                  'caller', 'functions'))
        for path, spec in PATHS.items():
            for v in ('rc', 'tab', 'eh'):
                if v == 'tab':
                    specs = [(u if u in objs['tab'] else u, rx) for u, rx in spec['rc']
                             if u in objs['tab']]
                    if not specs:
                        continue
                else:
                    specs = spec[v]
                code, uw, ls, names = path_sizes(objs, v, specs)
                ccode = cuw = cls = 0
                if spec['caller'] and v != 'tab':
                    ccode, cuw, cls, _ = path_sizes(objs, v, [('callers', spec['caller'])])
                print('%-15s %-6s %6d %6d %6d %6s  %s' % (
                    path, v, code, uw, ls,
                    '%d+%d+%d' % (ccode, cuw, cls) if spec['caller'] and v != 'tab' else '-',
                    ' '.join(sorted(set(names)))))

        # Link and run.
        sysobj = o('sys')
        sh(cfg['cc'] + ['-c', os.path.join(PRIOR, 'sys.S'), '-o', sysobj])
        stubobj = o('stubs')
        sh(cfg['cc'] + run_link.COMMON + (['-DPROBE_REGISTER_FRAMES'] if t == 'rv32' else []) +
           ['-c', os.path.join(PRIOR, 'stubs.c'), '-o', stubobj])
        extraobj = o('libc_extra')
        sh(cfg['cc'] + run_link.COMMON + ['-c', os.path.join(HERE, 'libc_extra.c'), '-o',
                                          extraobj])
        endobj = o('eh_end')
        sh(cfg['cc'] + ['-c', os.path.join(PRIOR, 'eh_end.S'), '-o', endobj])
        counts = {}
        for v in ('rc', 'eh'):
            units = (['parser', 'hpack', 'tcp'] if v == 'rc' else
                     ['http_head_eh', 'hpack_eh', 'hpack_tree', 'tcp_parse_eh']) + \
                ['callers', 'chain', 'driver']
            libs = cfg['base_libs'] if v == 'rc' else cfg['libs']
            tail = [endobj] if cfg.get('eh_end') and v == 'eh' else []
            elf = os.path.join(a.out, '%s-%s.elf' % (t, v))
            link = cfg['link'] + [sysobj] + [objs[v][u] for u in units] + [stubobj, extraobj] + libs + \
                tail + ['-o', elf]
            sh(link)
            run = cfg['run'] or QEMU[t]
            rc = subprocess.run((cfg['run'] or []) + [elf], capture_output=True).returncode
            log = os.path.join(a.out, '%s-%s.log' % (t, v))
            counts[v] = count_instructions(run + [elf], log)
            if not a.keep_logs:
                os.unlink(log)
            s = run_link.sections(elf)
            print('link %-3s exit %d  image text %d, eh tables %d' % (v, rc, s['text'], s['eh']))
        # Steady state: instructions of one operation. once: what the first operation
        # executed beyond that (one-time work, such as the runtime sorting the FDEs).
        print('%-15s %-18s %8s %8s %8s %9s %9s' % ('path', 'case', 'rc insn', 'eh insn',
                                                    'eh-rc', 'rc once', 'eh once'))
        for cid, path, case in CASES:
            r, e = counts['rc'][cid][0], counts['eh'][cid][0]
            print('%-15s %-18s %8d %8d %+8d %9d %9d' % (path, case, r, e, e - r,
                                                       counts['rc'][cid][1],
                                                       counts['eh'][cid][1]))
        print()


if __name__ == '__main__':
    main()
