#!/usr/bin/env python3
"""Storage demo on QEMU (decision 0051).

usage: storage_test.py <image> [--arch x86_64|aarch64] [--timeout S] [--unmarked]

Makes a 64 MiB test disk (GPT by sgdisk: partition 1 FAT16 made by mkfs.fat holding
HELLO.TXT written by mtools, partition 2 with the image's mark, by which it may be
overwritten) and a 32 MiB NVMe disk with the mark, boots the
image with the first as a second virtio-blk device and the second as the namespace of an
NVMe controller, and checks that the image passed every stage. Then it checks the disks
on the host: the GPT with sgdisk -v, partition 1 and the NVMe disk (which the guest
formatted) with fsck.fat -n, and the files the guest wrote read back with mtools. Exits
77 (a skip) without the host tools.

With --unmarked the same disks have data after a first block of zeros (as an ext4 file
system has) in place of the mark: the image must say that it only read them, and every
byte of both must be as before.
"""
import argparse
import filecmp
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'test-runner'))
import qemu_run  # noqa: E402
import run_dir  # noqa: E402

SKIP = 77
DISK_MIB = 64
NVME_MIB = 32
P1_FIRST, P1_LAST = 2048, 2048 + 32 * 2048 - 1  # 32 MiB from 1 MiB
P2_FIRST = P1_LAST + 1
MARK = b'vtr: overwrite this disk'  # as vtr/block/testing/overwrite_mark.hpp
NO_MARK = bytes(1024) + b'a superblock'
GUEST_FILE = '::/Written by the guest/A file with a long name.txt'


def tool(name):
    for d in ('/usr/sbin', '/sbin', '/usr/bin', '/bin'):
        p = os.path.join(d, name)
        if os.access(p, os.X_OK):
            return p
    return None


def run(*cmd, **kw):
    return subprocess.run(list(cmd), check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, **kw).stdout


def put(path, at, data):
    with open(path, 'r+b') as f:
        f.seek(at)
        f.write(data)


def run_unmarked(args, disk, nvme):
    """The image with disks that it must leave alone; the test's exit status."""
    for path in (disk, nvme):
        shutil.copyfile(path, path + '.before')
    status, output = boot(args, disk, nvme)
    ok = status == qemu_run.SUCCESS
    if not ok:
        print('storage_test: guest exit status %s (expected %d)' % (status, qemu_run.SUCCESS))
    for want in ('partition: GPT, primary is sound, backup is sound',
                 "the test disk's partition 2 does not carry the mark: the disk was only read",
                 'the NVMe namespace does not carry the mark: the disk was only read',
                 'storage demo: ok'):
        if want not in output:
            print('storage_test: missing %r' % want)
            ok = False
    for path in (disk, nvme):
        if not filecmp.cmp(path, path + '.before', shallow=False):
            print('storage_test: %s was written' % os.path.basename(path))
            ok = False
    print('storage_test: %s' % ('ok' if ok else 'FAILED'))
    return 0 if ok else 1


def boot(args, disk, nvme):
    """The guest's exit status and output."""
    g = qemu_run.Guest(args.image, arch=args.arch, cpu='host' if args.arch == 'x86_64' else 'max',
                       drives=[disk], nvme_drives=[nvme])
    try:
        status = g.wait_exit(args.timeout)
        g.reader.join(2)
        return status, g.output
    finally:
        g.kill()


def make_disk(path, tools):
    with open(path, 'wb') as f:
        f.truncate(DISK_MIB << 20)
    run(tools['sgdisk'], '-o', '-n', '1:%d:%d' % (P1_FIRST, P1_LAST), '-t', '1:0700',
        '-n', '2:0:0', '-t', '2:8300', path)
    p1_kib = (P1_LAST - P1_FIRST + 1) // 2
    run(tools['mkfs.fat'], '-F', '16', '--offset', str(P1_FIRST), path, str(p1_kib))
    hello = os.path.join(os.path.dirname(path), 'hello.txt')
    with open(hello, 'w') as f:
        f.write('hello from the host\n')
    env = dict(os.environ, MTOOLS_SKIP_CHECK='1')
    run(tools['mcopy'], '-i', '%s@@%d' % (path, P1_FIRST * 512), hello, '::/HELLO.TXT', env=env)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('image')
    ap.add_argument('--arch', default='x86_64')
    ap.add_argument('--timeout', type=float, default=100)
    ap.add_argument('--unmarked', action='store_true')
    args = ap.parse_args()
    tools = {n: tool(n) for n in ('sgdisk', 'mkfs.fat', 'fsck.fat', 'mcopy', 'mtype')}
    if not all(tools.values()):
        print('storage_test: skipped: sgdisk, mkfs.fat, fsck.fat or mtools missing')
        return SKIP
    tmp = run_dir.make('storage')
    try:
        disk = os.path.join(tmp, 'disk.img')
        make_disk(disk, tools)
        nvme = os.path.join(tmp, 'nvme.img')
        with open(nvme, 'wb') as f:
            f.truncate(NVME_MIB << 20)
        first = NO_MARK if args.unmarked else MARK
        put(disk, P2_FIRST * 512, first)
        put(nvme, 0, first)
        if args.unmarked:
            return run_unmarked(args, disk, nvme)
        status, output = boot(args, disk, nvme)
        ok = True
        if status != qemu_run.SUCCESS:
            print('storage_test: guest exit status %s (expected %d)' % (status, qemu_run.SUCCESS))
            ok = False
        for want in ('esp: FAT.*a PE image', 'partition: GPT, primary is sound, backup is sound',
                     'contract: every block case passed',
                     'fat: HELLO.TXT says "hello from the host"',
                     'clean', r'nvme: namespace 1, \d+ blocks of 512 bytes',
                     'nvme: every block case passed on the namespace',
                     r'nvme: 64 KiB of a file written in \d+ us and read in \d+ us',
                     r'nvme: FAT16 formatted, NVME.TXT written \(12345 bytes\); clean',
                     'storage demo: ok'):
            if not re.search(want, output):
                print('storage_test: missing %r' % want)
                ok = False
        if not ok:
            return 1
        # The host's view of what the guest wrote.
        out = subprocess.run([tools['sgdisk'], '-v', disk], stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True).stdout
        if 'No problems found' not in out:
            print('storage_test: sgdisk -v:\n' + out)
            ok = False
        p1 = os.path.join(tmp, 'p1.img')
        with open(disk, 'rb') as src, open(p1, 'wb') as dst:
            src.seek(P1_FIRST * 512)
            dst.write(src.read((P1_LAST - P1_FIRST + 1) * 512))
        fsck = subprocess.run([tools['fsck.fat'], '-n', p1], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True)
        if fsck.returncode != 0:
            print('storage_test: fsck.fat -n found problems:\n' + fsck.stdout)
            ok = False
        env = dict(os.environ, MTOOLS_SKIP_CHECK='1')
        text = subprocess.run([tools['mtype'], '-i', p1, GUEST_FILE], stdout=subprocess.PIPE,
                              env=env).stdout
        want = bytes(ord('a') + i % 26 for i in range(40000))
        if text != want:
            print('storage_test: the guest\'s file reads back as %d bytes, not the 40000 written'
                  % len(text))
            ok = False
        # The NVMe namespace: a FAT volume the guest formatted, with its file.
        fsck = subprocess.run([tools['fsck.fat'], '-n', nvme], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True)
        if fsck.returncode != 0:
            print('storage_test: fsck.fat -n on the NVMe disk found problems:\n' + fsck.stdout)
            ok = False
        text = subprocess.run([tools['mtype'], '-i', nvme, '::/NVME.TXT'], stdout=subprocess.PIPE,
                              env=env).stdout
        want = bytes(ord('0') + i % 10 for i in range(12345))
        if text != want:
            print('storage_test: NVME.TXT reads back as %d bytes, not the 12345 written'
                  % len(text))
            ok = False
        print('storage_test: %s' % ('ok' if ok else 'FAILED'))
        return 0 if ok else 1
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == '__main__':
    sys.exit(main())
