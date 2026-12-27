"""Runs dhcp6_watch (the command given) in three networks at once: one whose router comes late, one
whose server has no address left, and one that gets other addresses."""
import pathlib
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402


def begin():
    net.enter('dnsmasq')
    net.add_device('tap0', 'tap', 'fd00::1/64')


def router_comes_late():
    begin()
    program = net.start('./dhcp6_watch', ready=False)
    net.hear(program)
    net.start_dnsmasq('-i tap0 --enable-ra -F fd00::50,fd00::99', port=547)
    net.hear(program)


def no_address_left():
    begin()
    net.start_dnsmasq('-i tap0 --enable-ra -F fd00::50,fd00::50 -G id:01:02,[fd00::50]', port=547)
    net.hear(net.start('./dhcp6_watch', ready=False))


def other_addresses():
    begin()
    server = net.start_dnsmasq('-i tap0 --enable-ra -F fd00::50,fd00::99', port=547)
    program = net.start('./dhcp6_watch', ready=False)
    net.hear(program)
    net.end(server)
    net.show('ip address add fd01::1/64 dev tap0; ip address del fd00::1/64 dev tap0')
    net.start_dnsmasq('-i tap0 --enable-ra -F fd01::50,fd01::99', port=547)
    net.show('ip link set tap0 carrier off; sleep 2; ip link set tap0 carrier on')
    net.hear(program)
    net.hear(program)


net.side_by_side(router_comes_late, no_address_left, other_addresses)
