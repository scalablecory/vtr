"""Runs dhcp6_first (the command given) in a network of its own, where dnsmasq is the router's voice
and the DHCPv6 server. Linux then pings the machine."""
import pathlib
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402

net.enter('dnsmasq', 'ping')
net.add_device('tap0', 'tap', 'fd00::1/64')
net.start_dnsmasq('-i tap0 --enable-ra -F fd00::50,fd00::99', port=547)
program = net.start('./dhcp6_first')
address = net.hear(program).split()[3]
net.hear(program)
net.show('sleep 2; ping -c 1 ' + address)  # after the machine's question to its neighbors
net.end(program)
net.show('grep -o DHCPRELEASE.* server.log')
