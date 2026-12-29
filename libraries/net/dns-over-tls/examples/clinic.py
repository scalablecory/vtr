"""Runs clinic against a private name server: OpenSSL (Python's ssl module) at 192.0.2.53, port 853,
which passes the questions on to dnsmasq, in a network of its own (web-client's small_web.py). The
system's name server there knows the names too, and counts who asks it: in the clear, so nobody
should. One question of this script's own shows that it counts."""
import os
import pathlib
import shutil
import socket
import struct
import subprocess
import sys
import time

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path[:0] = [str(ROOT / 'libraries/net/web-client/examples'), str(ROOT / 'tools/netns')]
import netns  # noqa: E402
import run_dir  # noqa: E402
import small_web  # noqa: E402
import small_network  # noqa: E402  (small_web has its directory)

DNSMASQ = ('127.0.0.1', 5300)
in_the_clear = 0
connections = 0


def ask(question, server):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.settimeout(2)
        s.sendto(question, server)
        return s.recv(4096)


def talk(heard, said):
    """One connection of a private name server (RFC 7858): each message has its length first."""
    global connections
    connections += 1
    while size := heard.read(2):
        answer = ask(heard.read(struct.unpack('>H', size)[0]), DNSMASQ)
        said.write(struct.pack('>H', len(answer)) + answer)


def counted(query, names, answer=small_network.answer):
    global in_the_clear
    in_the_clear += 1
    return answer(query, names)


if not shutil.which('dnsmasq'):
    print('SKIP: dnsmasq is not installed')
    sys.exit(77)
small_network.answer = counted
small_web.enter({'https://clinic.example': {
    '/hours': (200, {'Content-Type': 'text/plain'}, b'Monday to Friday, 8:00 to 17:00\n')},
    'domain-s://dns.example': talk}, at={'dns.example': '192.0.2.53'})
tmp = pathlib.Path(run_dir.make('clinic'))
log = tmp / 'log'
dnsmasq = subprocess.Popen(
    ['dnsmasq', '--user=root', '--group=root', '--conf-file=/dev/null', '--no-resolv',
     '--keep-in-foreground', '--no-hosts', '--host-record=clinic.example,127.0.0.2',
     '--local=/example/', f'--port={DNSMASQ[1]}', '--listen-address=127.0.0.1',
     '--bind-interfaces', '--log-queries', f'--log-facility={log}', f'--pid-file={tmp}/pid'],
    env=dict(os.environ, LD_PRELOAD=netns._shim(str(tmp))))
try:
    question = struct.pack('>6H', 7, 0x0100, 1, 0, 0, 0) + small_network.wire('clinic.example')
    question += b'\0\1\0\1'
    for _ in range(100):
        try:
            ask(question, DNSMASQ)
            break
        except OSError:
            time.sleep(0.05)
    in_the_clear = 0  # Python's own web servers have looked up their names
    before = len(log.read_text())
    small_web.run('192.0.2.53', 'dns.example')
    asked = [line.split('query')[1].split(' from')[0]
             for line in log.read_text()[before:].splitlines() if 'query[' in line]
    print(f'(asked in private on {connections} connection: {", ".join(sorted(asked))}; '
          f'in the clear: {in_the_clear})')
    small_web.run('192.0.2.53', 'dns.other.example')
    small_web.run('127.0.0.2', 'dns.example')
    small_network.put_file('/etc/hosts', '127.0.0.2 clinic.example\n')
    print("(now the clinic is in this computer's hosts file)")
    small_web.run('127.0.0.2', 'dns.example')
    small_web.loses('127.0.0.2', 'dns.example')
    print(f'(in the clear: {in_the_clear})')
    ask(question, ('127.0.0.1', 53))
    if in_the_clear != 1:
        sys.exit('the name server in the clear does not count its questions')
finally:
    dnsmasq.terminate()
    dnsmasq.wait(timeout=10)
