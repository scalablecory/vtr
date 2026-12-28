"""Runs plant_pot_first (the command given) in three networks at once, with dnsmasq in the first
two: a good day, a bad one, and a computer that has no such device."""
import pathlib
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402

SERVER = '-p 0 -i tap0 -F 10.0.0.50,10.0.0.99'


def begin():
    net.enter('dnsmasq', 'curl')
    net.add_device('tap0', 'tap', '10.0.0.1/24')
    net.start_dnsmasq(SERVER)
    pot = net.start('./plant_pot_first 2>&1', ready=False)
    for _ in range(3):
        net.hear(pot)
    return pot


def good_day():
    pot = begin()
    net.show('curl -s 10.0.0.94')
    net.show('curl -s -X PUT 10.0.0.94/water')
    net.show('curl -s 10.0.0.94')
    net.end(pot)
    net.show('grep -o DHCPRELEASE.* server.log')


def bad_day():
    pot = begin()
    net.show('ip link del tap0')
    net.hear(pot, but='is down')  # Linux turns it off a moment before it is gone
    net.show('ip tuntap add dev tap0 mode tap')
    net.hear(pot)
    net.show('ip address add 10.0.0.1/24 dev tap0')
    net.show('ip link set tap0 up')
    net.hear(pot)
    net.show('curl -s 10.0.0.94')


def no_device():
    net.enter()
    net.show('./plant_pot_first 2>&1')


net.side_by_side(good_day, bad_day, no_device)
