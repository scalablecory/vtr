"""Runs tcp_web (the command given) in a network of its own and visits it with curl, by the
commands that the guide tells its reader to type. Then, without a word unless it goes wrong:
visitors one after another, two at once, and one who sends more than the server keeps."""
import fcntl
import os
import pathlib
import shutil
import struct
import subprocess
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import netns  # noqa: E402

PAGE = 'http://192.0.2.2/'
TEXT = b'Hello from a TCP of our own.\n'
TUNSETIFF, IFF_TUN_NO_PI = 0x400454ca, 0x1001


def skip(why):
    print('SKIP:', why, flush=True)
    sys.exit(77)


def check_machine():
    """Skips where this machine has not what the example needs, whatever the example does."""
    for program in ('unshare', 'ip', 'curl'):
        if not shutil.which(program):
            skip('no ' + program)
    if subprocess.run(['unshare', '-Urn', 'true'], stderr=subprocess.DEVNULL).returncode != 0:
        skip('this system gives no network namespace')


def check_tun():
    try:
        with open('/dev/net/tun', 'r+b', buffering=0) as tun:
            fcntl.ioctl(tun, TUNSETIFF, struct.pack('16sH22x', b'probe', IFF_TUN_NO_PI))
    except OSError as e:
        skip('this system gives no TUN device (%s)' % e.strerror)


def show(line):
    """Shows a command line, runs it, and shows what it says."""
    print('#', line, flush=True)
    subprocess.run(line.split(), stderr=subprocess.STDOUT, timeout=30)


def visit(*options):
    return subprocess.Popen(['curl', '-sS', '--max-time', '20', *options, PAGE],
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE)


def expect_page(visitor, body=None):
    got = visitor.communicate(body)[0]
    if visitor.returncode != 0 or got != TEXT:
        sys.exit('curl ended with %d and got %r' % (visitor.returncode, got))


if os.environ.get('VTR_IN_NETNS') != '1':
    check_machine()
netns.reexec_in_netns()
check_tun()
print('$ unshare -rn', flush=True)  # as reexec_in_netns did
show('ip tuntap add dev tun0 mode tun')
show('ip address add 192.0.2.1/24 dev tun0')
show('ip link set tun0 up')
print('# ./tcp_web &', flush=True)
server = subprocess.Popen(sys.argv[1:], stdout=subprocess.PIPE)
try:
    ready = server.stdout.readline().decode()
    if not ready:
        sys.exit('tcp_web did not open its page')
    print(ready, end='', flush=True)
    show('curl -si ' + PAGE)
    show('curl -sS http://192.0.2.2:81/')
    for _ in range(20):
        expect_page(visit())
    both = [visit(), visit()]
    for one in both:
        expect_page(one)
    expect_page(visit('--data-binary', '@-'), bytes(100_000))
    if server.poll() is not None:
        sys.exit('tcp_web has ended with %d' % server.returncode)
finally:
    server.kill()
    server.wait()
