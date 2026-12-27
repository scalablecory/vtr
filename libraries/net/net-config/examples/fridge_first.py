"""Runs fridge_first (the command given) in four networks at once, with dnsmasq and Python's web
server in them: a good day, the cable out, no DHCP server, and one without an address left."""
import pathlib
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402

RANGE = '-i tap0 -F 10.0.0.50,10.0.0.99'


def begin():
    net.enter('dnsmasq', 'dig')
    net.show('ip link set lo up')
    net.add_device('tap0', 'tap', '10.0.0.1/24')


def good_day():
    begin()
    net.start_dnsmasq(RANGE + ' --address=/lab.example/10.0.0.1')
    net.show('echo 4 > degrees')
    web = net.start('python3 -m http.server 80 2> web.log', ready=False)
    fridge = net.start('./fridge_first', ready=False)
    net.hear(fridge)
    net.show('dig +short @10.0.0.1 fridge-3')
    net.show('echo 3 > degrees')
    net.hear(fridge)
    net.show('rm degrees')
    net.hear(fridge)
    net.end(web, status=-15)
    net.hear(fridge)
    net.end(fridge)
    net.show('grep -o DHCPRELEASE.* server.log')


def no_server():
    begin()
    net.hear(net.start('./fridge_first', ready=False))


def no_address_left():
    begin()
    net.start_dnsmasq('-i tap0 -F 10.0.0.50,10.0.0.50 -G 02:00:00:00:00:09,10.0.0.50')
    net.hear(net.start('./fridge_first', ready=False))


def cable_is_out():
    begin()
    net.start_dnsmasq(RANGE + ' --address=/lab.example/10.0.0.1')
    net.show('echo 4 > degrees')
    net.start('python3 -m http.server 80 2> web.log', ready=False)
    fridge = net.start('./fridge_first', ready=False)
    net.hear(fridge)
    net.show('ip link set tap0 carrier off')
    net.hear(fridge)
    net.show('ip link set tap0 carrier on')
    net.hear(fridge)


net.side_by_side(good_day, cable_is_out, no_server, no_address_left)
