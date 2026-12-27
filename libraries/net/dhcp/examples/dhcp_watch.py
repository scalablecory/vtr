"""Runs dhcp_watch (the command given) in three networks at once: one whose server comes late, one
whose server has no address left, and one whose server changes its mind."""
import pathlib
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402


def begin():
    net.enter('dnsmasq')
    net.add_device('tap0', 'tap', '10.0.0.1/24')


def cable_out_and_in():  # Linux tells of it within a second
    net.show('ip link set tap0 carrier off; sleep 2; ip link set tap0 carrier on')


def server_comes_late():
    begin()
    program = net.start('./dhcp_watch', ready=False)
    net.hear(program)
    net.start_dnsmasq('-i tap0 -F 10.0.0.50,10.0.0.99')
    cable_out_and_in()
    net.hear(program)


def no_address_left():
    begin()
    net.start_dnsmasq('-i tap0 -F 10.0.0.50,10.0.0.50 -G 02:00:00:00:00:09,10.0.0.50')
    net.hear(net.start('./dhcp_watch', ready=False))
    net.show('grep -m 1 -o DHCPDISCOVER.* server.log')


def server_changes_its_mind():
    begin()
    server = net.start_dnsmasq('-i tap0 -F 10.0.0.50,10.0.0.99')
    program = net.start('./dhcp_watch', ready=False)
    net.hear(program)
    net.end(server)
    net.start_dnsmasq('-i tap0 -F 10.0.0.100,10.0.0.149 --dhcp-authoritative')
    cable_out_and_in()
    net.hear(program)
    net.hear(program)


net.side_by_side(server_comes_late, no_address_left, server_changes_its_mind)
