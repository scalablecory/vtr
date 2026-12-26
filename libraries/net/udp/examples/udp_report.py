"""Runs udp_report (the command given) in a network of its own, with two netcats on Linux's
sockets as its log servers, one for IPv4 and one for IPv6."""
import pathlib
import select
import subprocess
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402


def listens(table):
    """Whether somebody is at port 514 (0x0202)."""
    return ':0202 ' in pathlib.Path('/proc/self/net', table).read_text()


net.enter('nc')
if 'OpenBSD' not in subprocess.run(['nc', '-h'], capture_output=True, text=True).stderr:
    net.skip('no OpenBSD netcat')
if not pathlib.Path('/proc/self/net/udp6').exists():
    net.skip('this system has no IPv6')
net.add_device('tun0', 'tun', '192.0.2.1/24', '2001:db8::1/64')
# -d: a shell stops a program behind it that reads the terminal.
servers = [net.start('nc -dul 192.0.2.1 514', ready=False),
           net.start('nc -dul 2001:db8::1 514', ready=False)]
net.wait_until(lambda: listens('udp') and listens('udp6'), 'no netcat listens')
net.show('echo "door open" | ./udp_report')
for server in servers:
    net.wait_until(lambda: select.select([server.stdout], [], [], 0)[0], 'a line has not come')
    print(server.stdout.readline().decode(), end='', flush=True)
net.show('seq -s , 500 | ./udp_report || echo "it says so in its exit status"')
