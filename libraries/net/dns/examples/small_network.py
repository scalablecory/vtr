"""A network for the examples that use real sockets: this machine alone, with a small DNS
server on 127.0.0.1 that /etc/resolv.conf names. No query leaves it, nothing outside it
changes, and it needs no rights (an unprivileged user, network and mount namespace)."""
import os
import pathlib
import socket
import struct
import subprocess
import sys
import tempfile
import threading

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import netns  # noqa: E402

A, CNAME, AAAA = 1, 5, 28
_files = {}  # put_file's, by path


def wire(name):
    return b''.join(bytes([len(p)]) + p.encode() for p in name.split('.')) + b'\0'


def rdata(kind, value):
    if kind == CNAME:
        return wire(value)
    return socket.inet_pton(socket.AF_INET if kind == A else socket.AF_INET6, value)


def answer(query, names):
    """The answer to a query, from `names`: each name's list of (type, value)."""
    end = query.index(b'\0', 12)
    labels, i = [], 12
    while i < end:
        labels.append(query[i + 1:i + 1 + query[i]].decode())
        i += 1 + query[i]
    asked = struct.unpack('>H', query[end + 1:end + 3])[0]
    name = '.'.join(labels)
    records, owner = [], name
    while owner:
        entries, here = names.get(owner, []), owner
        owner = None
        for kind, value in entries:
            if kind in (asked, CNAME):
                data = rdata(kind, value)
                records.append(wire(here) + struct.pack('>HHIH', kind, 1, 300, len(data)) + data)
            if kind == CNAME:
                owner = value
    flags = 0x8180 | (0 if name in names else 3)
    header = query[:2] + struct.pack('>5H', flags, 1, len(records), 0, 0)
    return header + query[12:end + 5] + b''.join(records)


def _serve(sock, names):
    while True:
        query, sender = sock.recvfrom(512)
        sock.sendto(answer(query, names), sender)


def put_file(path, text):
    """Gives the network's programs a file of their own in the place of this machine's. A
    second text for the same path goes into the same file."""
    conf = _files.get(path)
    if conf is None:
        with tempfile.NamedTemporaryFile('w', suffix='.conf') as named:
            netns.sh('mount', '--bind', named.name, os.path.realpath(path))
            conf = _files[path] = open(named.name, 'w', encoding='utf-8')
    conf.seek(0)
    conf.truncate()
    conf.write(text)
    conf.flush()


def enter(names):
    """Starts this script again in the network, and there the DNS server for `names`."""
    netns.reexec_in_netns(mount=True)
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    put_file('/etc/resolv.conf', 'nameserver 127.0.0.1\n')
    server = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    server.bind(('127.0.0.1', 53))
    threading.Thread(target=_serve, args=(server, names), daemon=True).start()


def run(*arguments):
    """Runs the example, whose command this script was given, and shows its command line."""
    print('$', pathlib.Path(sys.argv[1]).name, *arguments, flush=True)
    subprocess.run(sys.argv[1:] + list(arguments), check=True, timeout=30)
