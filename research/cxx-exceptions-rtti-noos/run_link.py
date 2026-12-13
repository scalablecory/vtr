#!/usr/bin/env python3
"""Link probe.cpp three ways per target against the toolchain's own C++ runtime, report the
image's sections and the C-library symbols the runtime needed, and run it.

    run_link.py [--out DIR] [--target x86_64,aarch64,cortex-m33,rv32]

For research/cxx-exceptions-rtti-noos.md. Each target's compiler, flags and runtime
libraries are those of the project's no-OS toolchain file (cmake/toolchains/), with
-fexceptions or -frtti added. The images are static Linux ELF processes only so they can
run here (natively, or under qemu-user); they use no libc (sys.S, stubs.c). The UEFI and
kernel images are static PIE or fixed-address images with the same sections.
"""
import argparse
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
READELF = '/usr/bin/llvm-readelf-20'
NM = '/usr/bin/llvm-nm-20'
ARM = '/opt/devkitpro/devkitARM'
RV = os.path.expanduser('~/.local/opt/xpack/xpack-riscv-none-elf-gcc-15.2.0-1')
COMMON = ['-ffreestanding', '-fno-stack-protector', '-fno-threadsafe-statics',
          '-ffunction-sections', '-fdata-sections', '-ffp-contract=off']

TARGETS = {
    'x86_64': dict(
        cxx=['/usr/bin/clang++-20', '--target=x86_64-linux-gnu', '-O2', '-mno-red-zone',
             '-fno-pie'],
        cc=['/usr/bin/clang-20', '--target=x86_64-linux-gnu', '-O2', '-fno-pie'],
        link=['/usr/bin/ld.lld-20', '-static', '--gc-sections', '--eh-frame-hdr', '-e',
              '_start'],
        libs=['/usr/lib/gcc/x86_64-linux-gnu/14/libsupc++.a',
              '/usr/lib/gcc/x86_64-linux-gnu/14/libgcc_eh.a',
              '/usr/lib/gcc/x86_64-linux-gnu/14/libgcc.a'],
        base_libs=['/usr/lib/gcc/x86_64-linux-gnu/14/libgcc.a'],
        run=[]),
    'aarch64': dict(
        cxx=['/usr/bin/clang++-20', '--target=aarch64-linux-gnu', '-O2',
             '-mno-outline-atomics', '-fno-pie'],
        cc=['/usr/bin/clang-20', '--target=aarch64-linux-gnu', '-O2', '-mno-outline-atomics',
            '-fno-pie'],
        link=['/usr/bin/ld.lld-20', '-static', '--gc-sections', '--eh-frame-hdr', '-e',
              '_start'],
        libs=['/usr/lib/gcc-cross/aarch64-linux-gnu/13/libsupc++.a',
              '/usr/lib/gcc-cross/aarch64-linux-gnu/13/libgcc_eh.a',
              '/usr/lib/gcc-cross/aarch64-linux-gnu/13/libgcc.a'],
        base_libs=['/usr/lib/gcc-cross/aarch64-linux-gnu/13/libgcc.a'],
        run=['/usr/bin/qemu-aarch64']),
    'cortex-m33': dict(
        cxx=[ARM + '/bin/arm-none-eabi-g++', '-mcpu=cortex-m33', '-mthumb', '-mfloat-abi=soft',
             '-Os'],
        cc=[ARM + '/bin/arm-none-eabi-gcc', '-mcpu=cortex-m33', '-mthumb', '-mfloat-abi=soft',
            '-Os'],
        link=[ARM + '/bin/arm-none-eabi-ld', '-static', '--gc-sections', '-e', '_start'],
        libs=[ARM + '/arm-none-eabi/lib/thumb/v6-m/nofp/libsupc++.a',
              ARM + '/lib/gcc/arm-none-eabi/16.1.0/thumb/v6-m/nofp/libgcc.a'],
        base_libs=[ARM + '/lib/gcc/arm-none-eabi/16.1.0/thumb/v6-m/nofp/libgcc.a'],
        run=['/usr/bin/qemu-arm']),
    'rv32': dict(
        cxx=[RV + '/bin/riscv-none-elf-g++',
             '-march=rv32imac_zicsr_zifencei_zba_zbb_zbs_zbkb_zcb_zcmp', '-mabi=ilp32',
             '-mcmodel=medany', '-Os', '-DPROBE_REGISTER_FRAMES'],
        cc=[RV + '/bin/riscv-none-elf-gcc',
            '-march=rv32imac_zicsr_zifencei_zba_zbb_zbs_zbkb_zcb_zcmp', '-mabi=ilp32',
            '-mcmodel=medany', '-Os', '-DPROBE_REGISTER_FRAMES'],
        link=[RV + '/bin/riscv-none-elf-ld', '-static', '--gc-sections', '-e', '_start',
              '--defsym=__eh_frame_start=ADDR(.eh_frame)'],
        eh_end=True,
        libs=[RV + '/riscv-none-elf/lib/rv32imc/ilp32/libsupc++.a',
              RV + '/lib/gcc/riscv-none-elf/15.2.0/rv32imc/ilp32/libgcc.a'],
        base_libs=[RV + '/lib/gcc/riscv-none-elf/15.2.0/rv32imc/ilp32/libgcc.a'],
        # QEMU 8.2's default CPU has D, whose compressed loads and stores share Zcmp's
        # encodings: name the image's ISA (Hazard3) instead.
        run=['/usr/bin/qemu-riscv32', '-cpu', 'rv32,zba=true,zbb=true,zbs=true,zbkb=true,'
             'zcb=true,zcmp=true,f=false,d=false,zfa=false']),
}
MODES = {
    'rc': ['-DPROBE_RC', '-fno-exceptions', '-fno-rtti', '-fno-asynchronous-unwind-tables',
           '-fno-unwind-tables'],
    'eh': ['-DPROBE_EH', '-fexceptions', '-fno-rtti'],
    'rtti': ['-DPROBE_RTTI', '-fno-exceptions', '-frtti', '-fno-asynchronous-unwind-tables',
             '-fno-unwind-tables'],
    # The eh program with malloc always failing (stubs.c built -DPROBE_NO_HEAP): does the
    # runtime's emergency pool carry a throw with no heap?
    'eh-noheap': ['-DPROBE_EH', '-fexceptions', '-fno-rtti'],
    # The throw crosses a frame built -fno-exceptions (probe_mix.cpp, flags in MIX).
    'mix-notab': ['-DPROBE_EH', '-DPROBE_MIX', '-fexceptions', '-fno-rtti'],
    'mix-tab': ['-DPROBE_EH', '-DPROBE_MIX', '-fexceptions', '-fno-rtti'],
}
MIX = {
    # A vtr library today: no exceptions, no unwind tables.
    'mix-notab': ['-fno-exceptions', '-fno-rtti', '-fno-asynchronous-unwind-tables',
                  '-fno-unwind-tables'],
    # No exceptions, but unwind tables: the throw can pass, the destructor has no pad.
    'mix-tab': ['-fno-exceptions', '-fno-rtti', '-funwind-tables'],
}



def arena(elf):
    """stubs.c's malloc arena (and the x86-64 probe's TCB) when linked: not the runtime's."""
    n = 0
    for line in sh([NM, '-S', elf]).splitlines():
        p = line.split()
        if len(p) == 4 and p[3] in ('arena', 'probe_tcb', 'probe_tls'):
            n += int(p[1], 16)
    return n


def sh(cmd, **kw):
    r = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if r.returncode:
        sys.exit('failed: %s\n%s' % (' '.join(cmd), r.stderr[-4000:]))
    return r.stdout


def sections(elf):
    out = dict(text=0, eh=0, ro=0, data=0, bss=0)
    for r in sh([READELF, '-S', '-W', elf]).splitlines():
        m = re.match(r'\s*\[\s*\d+\]\s+(\S+)\s+(\S+)\s+[0-9a-f]+\s+[0-9a-f]+\s+([0-9a-f]+)'
                     r'\s+\S+\s+(\S*)', r)
        if not m or 'A' not in m.group(4):
            continue
        name, size = m.group(1), int(m.group(3), 16)
        if name.startswith(('.text', '.init', '.fini')):
            out['text'] += size
        elif name.startswith(('.eh_frame', '.gcc_except_table', '.ARM.exidx', '.ARM.extab')):
            out['eh'] += size
        elif name.startswith(('.rodata', '.srodata', '.data.rel.ro')):
            out['ro'] += size
        elif name.startswith(('.bss', '.sbss', '.tbss')):
            out['bss'] += size
        elif not name.startswith(('.note', '.comment', '.rel')):
            out['data'] += size
    return out


def wanted(elf_objs, libs, link):
    """The C-library symbols the link needs from stubs.c: link without it, read the errors."""
    r = subprocess.run(link + ['--error-limit=0'] if 'lld' in link[0] else link,
                       capture_output=True, text=True)
    names = set(re.findall(r"undefined (?:symbol|reference to)[:]? [`']?([A-Za-z_][\w$.]*)",
                           r.stderr))
    return sorted(n for n in names if not n.startswith('probe_'))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--out', default=os.path.join(ROOT, 'build', 'eh-probe', 'link'))
    ap.add_argument('--target', default=','.join(TARGETS))
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    print('%-11s %-9s %7s %6s %6s %6s %6s %5s  %s' % (
        'target', 'mode', 'text', 'eh', 'ro', 'data', 'bss', 'exit', 'C library wanted'))
    for t in a.target.split(','):
        cfg = TARGETS[t]
        sysobj = os.path.join(a.out, t + '-sys.o')
        sh(cfg['cc'] + ['-c', os.path.join(HERE, 'sys.S'), '-o', sysobj])
        endobj = os.path.join(a.out, t + '-eh_end.o')
        sh(cfg['cc'] + ['-c', os.path.join(HERE, 'eh_end.S'), '-o', endobj])
        stubs = {}
        for v, extra in (('heap', []), ('noheap', ['-DPROBE_NO_HEAP'])):
            stubs[v] = os.path.join(a.out, '%s-stubs-%s.o' % (t, v))
            sh(cfg['cc'] + COMMON + extra +
               ['-c', os.path.join(HERE, 'stubs.c'), '-o', stubs[v]])
        for mode, flags in MODES.items():
            stubobj = stubs['noheap' if mode == 'eh-noheap' else 'heap']
            obj = os.path.join(a.out, '%s-%s.o' % (t, mode))
            sh(cfg['cxx'] + COMMON + ['-std=c++23'] + flags +
               ['-c', os.path.join(HERE, 'probe.cpp'), '-o', obj])
            objs = [obj]
            if mode in MIX:
                mixobj = os.path.join(a.out, '%s-%s-lib.o' % (t, mode))
                sh(cfg['cxx'] + COMMON + ['-std=c++23'] + MIX[mode] +
                   ['-c', os.path.join(HERE, 'probe_mix.cpp'), '-o', mixobj])
                objs.append(mixobj)
            libs = cfg['base_libs'] if mode == 'rc' else cfg['libs']
            elf = os.path.join(a.out, '%s-%s.elf' % (t, mode))
            need = wanted([sysobj] + objs, libs, cfg['link'] + [sysobj] + objs + libs +
                          ['-o', elf])
            tail = [endobj] if cfg.get('eh_end') else []
            sh(cfg['link'] + [sysobj] + objs + [stubobj] + libs + tail + ['-o', elf])
            s = sections(elf)
            rc = subprocess.run(cfg['run'] + [elf], capture_output=True).returncode
            print('%-11s %-9s %7d %6d %6d %6d %6d %5d  %s' % (
                t, mode, s['text'], s['eh'], s['ro'], s['data'], s['bss'] - arena(elf), rc,
                ' '.join(need) or '-'))


if __name__ == '__main__':
    main()
