"""Runs dhcp_first (the command given) in a network of its own, where dnsmasq gives out the
addresses. Linux then finds the machine by its name, and pings it."""
import pathlib
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402

net.enter('dnsmasq', 'dig', 'ping')
net.show('ip link set lo up')
net.add_device('tap0', 'tap', '10.0.0.1/24')
net.start_dnsmasq('-i tap0 -F 10.0.0.50,10.0.0.99')
program = net.start('./dhcp_first')
address = net.hear(program).split()[3].split('/')[0]  # after four to seven seconds
net.hear(program)
net.show('dig +short @10.0.0.1 coffee-machine')
net.show('ping -c 1 ' + address)
net.end(program)
net.show('grep -o DHCPRELEASE.* server.log')
