#!/usr/bin/env python3
"""Starts the shop that needs no operating system (image.cpp) in QEMU, by KVM.

Usage: image.py shop_uefi.img [--cores N] [--memory MB] --listen 127.0.0.1:8080
       --postgres 127.0.0.1:5432 ...

The machine has one processor, or N, and 1,024 MB of memory, or MB. By HTTP/3 1,024 MB are for some
4,500 connections that come at once: 10,000 of them took 1.8 GB (2026-12-30), and with too little
memory the rest are refused. With --end-at 127.0.0.1:PORT the first connection to that port ends it.

The other words are those of the shop on Linux, and the addresses too: a connection to them goes
into the machine, and the machine's to the databases come out of it, by QEMU's own network, or by a
cable when this runs under beside_the_image.py, as a test of the whole shop and every measurement
need it. QEMU's network lets one connection wait at a port. The words are written into a copy of the
image, with the texts of the certificate and the key, and the copy lives in memory alone. This
process becomes QEMU, so whoever started it ends it with SIGTERM."""
import os
import pwd
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
# conformance.py gives each server an empty HOME, and QEMU lies in the user's.
os.environ['HOME'] = pwd.getpwuid(os.getuid()).pw_dir
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', '..', 'tools', 'test-runner'))
import beside_the_image  # noqa: E402
import qemu_run  # noqa: E402

# Of image_shop.hpp's command_line: change both.
MARK, MARK_ROOM, ROOM, END = b'vtr shop: its command line', 32, 16 * 1024, b'\1'
HOST = '10.0.2.2'  # this machine's loopback, seen from inside


class Wrong(Exception):
    """What the person who started this has to know."""


def the_machine(words):
    """(its processors, its MB of memory, the words that are the shop's)."""
    has = {'--cores': 1, '--memory': 1024}
    while len(words) > 1 and words[0] in has and words[1].isdecimal():
        has[words[0]] = int(words[1])
        words = words[2:]
    return has['--cores'], has['--memory'], words


def for_the_machine(words):
    """(the words as the image is to have them, its ports)."""
    out, ports = [], []
    for at, word in enumerate(words):
        name = words[at - 1] if at % 2 else ''
        if name.startswith('--listen') or name == '--end-at':
            port = int(word.rpartition(':')[2])
            ports.append(port)
            word = '0.0.0.0:%d' % port
        elif name in ('--postgres', '--memcached') and word.startswith('127.0.0.1:'):
            word = HOST + word[len('127.0.0.1'):]
        elif name in ('--certificate', '--key'):
            with open(word, encoding='ascii') as f:
                word = f.read()
        out.append(word)
    return out, ports


def network(ports):
    """QEMU's network n0, on which this computer's 127.0.0.1 has the machine's ports."""
    if beside_the_image.here():
        for port in ports:
            beside_the_image.lead_to_the_machine(port)
        return 'tap,id=n0,ifname=%s,script=no,downscript=no' % beside_the_image.CABLE
    return 'user,id=n0' + ''.join(',hostfwd=%s:127.0.0.1:%d-:%d' % (protocol, port, port)
                                  for port in ports for protocol in ('tcp', 'udp'))


def written_into(image, words):
    """The image with this command line."""
    if image.count(MARK) != 1:
        raise Wrong('that file has no room for a command line: it is no image of the shop')
    start = image.index(MARK) + MARK_ROOM
    if image[start + ROOM:start + ROOM + 1] != END:
        raise Wrong('image_shop.hpp and image.py do not agree about command_line')
    if '' in words:
        raise Wrong('a word is empty')
    text = b''.join(word.encode() + b'\0' for word in words)
    if len(text) >= ROOM:
        raise Wrong('the words and the texts of the files are longer than %d bytes' % ROOM)
    return image[:start] + text.ljust(ROOM, b'\0') + image[start + ROOM:]


def in_memory(name, content):
    """The path of a file that this process has, and that goes with it."""
    fd = os.memfd_create(name, 0)
    with open(fd, 'wb', closefd=False) as f:
        f.write(content)
    return '/proc/self/fd/%d' % fd


def main():
    if len(sys.argv) < 3:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    cores, memory, words = the_machine(sys.argv[2:])
    try:
        with open(sys.argv[1], 'rb') as f:
            image = f.read()
        words, ports = for_the_machine(words)
        disk = in_memory('disk', written_into(image, words))
    except (OSError, Wrong) as why:
        print('image:', why, file=sys.stderr)
        return 1
    with open(qemu_run.vars_template('x86_64'), 'rb') as f:
        variables = in_memory('variables', f.read())
    command = qemu_run.qemu_command(disk, variables, memory=memory, smp=cores,
                                    devices=['e1000e,netdev=n0,romfile='])
    command += ['-netdev', network(ports)]
    os.execv(command[0], command)


if __name__ == '__main__':
    sys.exit(main())
