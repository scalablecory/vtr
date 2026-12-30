#!/usr/bin/env python3
"""Makes the disk of the databases' machine: a small Ubuntu 24.04 with PostgreSQL and memcached.

  make_disk.py                  # into the suite's folder (../database.py), some minutes
  make_disk.py --folder FOLDER

It needs no root and installs nothing here. Ubuntu's own cloud image starts in QEMU, and in there
in_builder.sh installs the packages onto a blank disk. They are those of one moment of Ubuntu's
archive (SNAPSHOT), so the same are found later too; apt checks the archive's signature.

FOLDER then has databases.vhdx for Hyper-V, the same disk as databases.raw for QEMU, the list of
its packages, and `key`, by which the suite gets in: the disk has only the public half, and nobody
gets in by a password. Each run makes a new key.
"""
import argparse
import hashlib
import importlib
import os
import shutil
import subprocess
import sys
import tempfile
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
SNAPSHOT = '20261229T000000Z'
RELEASE = 'https://cloud-images.ubuntu.com/minimal/releases/noble/release-20261211/'
IMAGE = 'ubuntu-24.04-minimal-cloudimg-amd64.img'
SHA256 = '998917f30f02a11770923b651ee0b8526b54096b375981b4b3d1fbf232e59b60'
MIB = 1 << 20
DISK = 1008  # MiB; as a VHDX it stays below the 1 GiB that the runner on Windows takes
LONGEST = 1500  # seconds for the whole installation
FILES = 'in_builder.sh', 'machine.py', 'machine.service', 'machine.network', 'way-in.service', \
    'sshd.conf'
MADE = '== the disk is made'
# The builder's own first start: it runs the script and turns itself off, whatever came of it. The
# script has the second serial port for itself: a login prompt cuts off who writes to the first.
USER_DATA = """#cloud-config
package_update: false
runcmd:
  - mkdir -p /files
  - mount -o ro LABEL=CIDATA /files
  - ln -s $(realpath /dev/disk/by-id/virtio-target) /target
  - bash -c 'bash /files/in_builder.sh $(realpath /target) /files %s > /dev/ttyS1 2>&1'
power_state: {mode: poweroff, delay: now, condition: true}
""" % SNAPSHOT


class Failed(Exception):
    """The text is for a person."""


def digest(name):
    with open(name, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def fetch(folder, url=RELEASE + IMAGE, wanted=SHA256):
    """The image, once; a file with other content than the one named above is never used."""
    name = os.path.join(folder, os.path.basename(url))
    if not os.path.exists(name) or digest(name) != wanted:
        with urllib.request.urlopen(url, timeout=60) as answer, open(name + '.part', 'wb') as f:
            shutil.copyfileobj(answer, f)
        if (found := digest(name + '.part')) != wanted:
            os.remove(name + '.part')
            raise Failed('%s has the sha256 %s, not %s' % (url, found, wanted))
        os.replace(name + '.part', name)
    return name


def run(*command):
    done = subprocess.run(command, capture_output=True, text=True, check=False)
    if done.returncode != 0:
        raise Failed('%s: %s' % (os.path.basename(command[0]), done.stderr.strip()[-1000:]))


def seed(folder, key):
    """The disk from which the builder takes its orders and this folder's files."""
    name = os.path.join(folder, 'seed.img')
    texts = {'user-data': USER_DATA, 'meta-data': 'instance-id: builder\n'}
    for each, text in texts.items():
        with open(os.path.join(folder, each), 'w', encoding='ascii') as f:
            f.write(text)
    run('mformat', '-C', '-i', name, '-v', 'CIDATA', '-f', '2880', '::')
    run('mcopy', '-i', name, *(os.path.join(folder, each) for each in texts),
        *(os.path.join(HERE, each) for each in FILES), '::')
    run('mcopy', '-i', name, key + '.pub', '::key.pub')
    return name


def machine_of_qemu(folder, cores, memory):
    """The words that start a PC with UEFI, as Ubuntu's image and the disk want it."""
    sys.path[:0] = [os.path.join(ROOT, 'tools/test-runner')]
    qemu_run = importlib.import_module('qemu_run')  # the project's own choice of a QEMU
    own = os.path.join(folder, 'firmware-vars')
    shutil.copyfile(qemu_run.OVMF_VARS, own)
    return [qemu_run.qemu_binary('qemu-system-x86_64'), '-machine', 'q35,accel=kvm', '-cpu',
            'host', '-smp', str(cores), '-m', str(memory), '-display', 'none', '-serial', 'stdio',
            '-no-reboot',
            '-drive', 'if=pflash,format=raw,readonly=on,file=' + qemu_run.OVMF_CODE,
            '-drive', 'if=pflash,format=raw,file=' + own]


def build(image, orders, target, folder, log):
    """Runs the builder to its end; what the script said is in `log`, and its start in another."""
    own = os.path.join(folder, 'builder.qcow2')
    run('qemu-img', 'create', '-q', '-f', 'qcow2', '-F', 'qcow2', '-b', image, own, '8G')
    with open(log + '-start', 'wb') as out:
        try:
            subprocess.run(
                [*machine_of_qemu(folder, 3, 3072), '-serial', 'file:' + log,
                 '-drive', 'if=virtio,format=qcow2,file=' + own,
                 '-drive', 'if=virtio,format=raw,readonly=on,file=' + orders,
                 '-drive', 'if=none,id=target,format=raw,discard=unmap,file=' + target,
                 '-device', 'virtio-blk-pci,drive=target,serial=target',
                 '-nic', 'user,model=virtio-net-pci'],
                stdin=subprocess.DEVNULL, stdout=out, stderr=out, timeout=LONGEST, check=True)
        except subprocess.TimeoutExpired:
            raise Failed('the builder did not end in %d s; it said: %s' % (LONGEST, log)) from None
        except subprocess.CalledProcessError as why:
            raise Failed('QEMU ended with %d: %s' % (why.returncode, log)) from None


def said(log):
    with open(log, encoding='utf-8', errors='replace') as f:
        return f.read().replace('\r', '').splitlines()


def make(folder):
    os.makedirs(folder, mode=0o700, exist_ok=True)
    image = fetch(folder)
    log = os.path.join(folder, 'builder.log')
    with tempfile.TemporaryDirectory(dir=folder, prefix='making-') as new:
        key, raw, disk = (os.path.join(new, each) for each in ('key', 'databases.raw',
                                                               'databases.vhdx'))
        run('ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-C', 'the suite', '-f', key)
        with open(raw, 'wb') as f:
            f.truncate(DISK * MIB)
        build(image, seed(new, key), raw, new, log)
        lines = said(log)
        if MADE not in lines:
            raise Failed('the disk was not made; the builder said: ' + log)
        sys.path[:0] = [os.path.join(ROOT, 'tools/image-builder')]
        with open(raw, 'rb') as f, open(disk, 'wb') as out:
            out.write(importlib.import_module('mkvhdx').fixed_vhdx(f.read()))
        for each in (key, key + '.pub', raw, disk):
            os.replace(each, os.path.join(folder, os.path.basename(each)))
    print('\n'.join(line for line in lines if line.startswith('== /') or line.split(' ')[0] in (
        'postgresql-16', 'memcached', 'linux-image-virtual', 'openssh-server')))
    print('%s: %s' % (os.path.join(folder, 'databases.vhdx'),
                      digest(os.path.join(folder, 'databases.vhdx'))))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--folder')
    folder = parser.parse_args(argv).folder
    if folder is None:
        sys.path[:0] = [os.path.dirname(HERE)]
        folder = os.path.join(importlib.import_module('database').folder(), 'machine')
    try:
        make(os.path.abspath(folder))
    except (Failed, OSError) as why:
        print('make_disk:', why, file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
