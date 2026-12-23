#!/usr/bin/env python3
"""hello-web's UEFI image on QEMU with no DHCP server, then one that starts (ctest
hello_web_link_local_qemu; hello.cpp passes web::link_local, decision 0112). In an
unprivileged network namespace, tap0 holds 169.254.200.1/16 and 192.168.100.1/24 and
nothing answers DHCP. In order:

1. the image's console and event log say it bound a 169.254/16 address once the option's
   wait passed with no lease; vtr.local resolves to it by an mDNS query from 169.254.200.1
   (the in-tree querier, netns.mdns_query, cross-checked with dig to port 5353), and GET /
   there is the greeting;
2. dnsmasq starts on tap0: the image's DHCP client, which has set the BROADCAST flag since
   it holds no lease (link_local_dhcp_host::broadcast_replies), takes the offer a host
   with a link-local address could not take by unicast; the console prints the lease's
   address, the console and the event log say the link-local address was given up for the
   lease, and GET / at the lease is the greeting. Every ARP packet the image sent from the
   link-local address went to the broadcast address (RFC 3927 2.5);
3. the carrier goes and returns (QEMU's set_link): the event log says both, the lease is
   confirmed, and GET / is the greeting again.

usage: link_local_qemu_test.py IMAGE [--arch x86_64|aarch64] [--cpu MODEL]
                               [--expect TEXT]...   (both as hello_qemu_test.py's)
"""
import os
import re
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'test-runner'))
sys.path.insert(0, HERE)
import hello_qemu_test as hello  # noqa: E402
import netns  # noqa: E402
import qemu_run  # noqa: E402

LINK_LOCAL_HOST = '169.254.200.1'
GREETING = 'Hello from vtr!\n'
# The UEFI host's console lines (host_link_local.hpp's print_then_tell, host.cpp's
# console_dhcp_host::changed): change both.
CLAIMED = r'^link-local address (169\.254\.\d+\.\d+) at (\d+) ms since power-on$'
LEASED = r'^address (192\.168\.100\.\d+) at (\d+) ms since power-on$'
GIVEN_UP = '^link-local address %s given up for a lease$'
# The event log's lines (event_log.hpp's host_events::link_local): change both.
LOG_BOUND = r' I net  link-local address %s bound$'
LOG_GIVEN_UP = r' I net  link-local address %s given up for a lease$'
# And of host_events::link: change both.
LOG_LINK = r' %s net  link %s$'


def plain(out):
    """The console so far, its colours removed."""
    return qemu_run.screen_text_module().SGR.sub('', hello.output(out))


def wait_for(out, guest, pattern, deadline, what):
    """The first match of `pattern` on the console before `deadline` (time.monotonic())."""
    while time.monotonic() < deadline and guest.poll() is None:
        found = re.search(pattern, plain(out), re.MULTILINE)
        if found:
            return found
        time.sleep(0.2)
    raise RuntimeError('no %s on the console' % what)


def arp_socket():
    """A packet socket that gets every ARP packet on tap0 from now on."""
    s = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(0x0806))
    s.bind(('tap0', 0x0806))
    s.setblocking(False)
    return s


def arp_problem(arp, address):
    """Why the ARP packets `arp` holds that were sent from `address` are not as RFC 3927 2.5
    has them, all to the broadcast address, or None; there must be one."""
    seen = 0
    while True:
        try:
            frame = arp.recv(2048)
        except BlockingIOError:
            break
        if frame[28:32] != socket.inet_aton(address):  # the sender's protocol address
            continue
        seen += 1
        if frame[0:6] != b'\xff' * 6:
            return 'an ARP packet from %s went to %s' % (address, frame[0:6].hex(':'))
    return None if seen else 'no ARP packet from %s seen' % address


def flap(out, guest, dns, tmp, lease, scale):
    """The carrier taken away and given back, and the lease confirmed after it."""
    acks = dns.read_log().count('DHCPACK(tap0) ' + lease)
    hello.monitor(tmp, 'set_link n0 off')
    wait_for(out, guest, LOG_LINK % ('W', 'down'), time.monotonic() + 5 * scale,
             'event log line for the carrier gone')
    hello.monitor(tmp, 'set_link n0 on')
    wait_for(out, guest, LOG_LINK % ('I', 'up'), time.monotonic() + 5 * scale,
             'event log line for the carrier back')
    until = time.monotonic() + 10 * scale
    while dns.read_log().count('DHCPACK(tap0) ' + lease) <= acks:
        if time.monotonic() > until:
            raise RuntimeError('the lease was not confirmed after the carrier returned')
        time.sleep(0.2)
    got = hello.get(lease, '/')
    if got != (200, GREETING):
        raise RuntimeError('GET / at %s after the carrier returned: %r' % (lease, got))
    print('link_local_qemu: the carrier gone and back, the lease confirmed, GET / 200')


def run(image, arch, out, tmp, started):
    arp = arp_socket()
    command = hello.boot_command(image, arch, tmp) + [
        '-monitor', 'unix:%s,server=on,wait=off' % os.path.join(tmp, 'monitor')]
    guest = subprocess.Popen(command, stdout=out, stderr=subprocess.STDOUT)
    scale = 1 if arch == 'x86_64' else 3
    dns = None
    try:
        # 1. No lease: the option's wait (10 s), probing and ANNOUNCE_WAIT (about 6 s).
        claimed = wait_for(out, guest, CLAIMED, started + 40 * scale, 'link-local address')
        absent = hello.missing_texts(hello.output(out))
        if absent:
            raise RuntimeError('not on the console: %r' % absent)
        address = claimed.group(1)
        print('link_local_qemu: %s claimed at %s ms since power-on' % (address, claimed.group(2)))
        wait_for(out, guest, LOG_BOUND % re.escape(address), started + 45 * scale,
                 'event log line for the link-local address')
        found = netns.resolve('vtr', time.time() + 10 * scale)
        if found != address:
            raise RuntimeError('vtr.local resolved to %s, not %s' % (found, address))
        got = hello.get(address, '/')
        if got != (200, GREETING):
            raise RuntimeError('GET / at %s: %r' % (address, got))
        print('link_local_qemu: vtr.local is %s, GET / 200 there' % address)
        # 2. A DHCP server: the lease's offer reaches the image by the BROADCAST flag.
        dns = netns.Dnsmasq('tap0')
        leased = wait_for(out, guest, LEASED, time.monotonic() + 45 * scale, 'lease')
        lease = leased.group(1)
        wait_for(out, guest, GIVEN_UP % re.escape(address), time.monotonic() + 5 * scale,
                 'link-local address given up for the lease')
        wait_for(out, guest, LOG_GIVEN_UP % re.escape(address), time.monotonic() + 5 * scale,
                 'event log line for the address given up')
        got = hello.get(lease, '/')
        if got != (200, GREETING):
            raise RuntimeError('GET / at the lease %s: %r' % (lease, got))
        print('link_local_qemu: leased %s at %s ms since power-on, GET / 200 there' %
              (lease, leased.group(2)))
        problem = arp_problem(arp, address)
        if problem:
            raise RuntimeError(problem)
        flap(out, guest, dns, tmp, lease, scale)
        return None, dns
    except RuntimeError as e:
        return str(e), dns
    finally:
        arp.close()
        guest.kill()
        guest.wait()
        if dns:
            dns.stop()


def main():
    image = sys.argv[1]
    arch = sys.argv[sys.argv.index('--arch') + 1] if '--arch' in sys.argv else 'x86_64'
    netns.reexec_in_netns()
    # The link-local address first: the mDNS query goes out from it.
    netns.setup_tap('tap0', LINK_LOCAL_HOST + '/16')
    netns.sh('ip', 'addr', 'add', hello.HOST_ADDR + '/24', 'dev', 'tap0')
    tmp = tempfile.mkdtemp(prefix='vtr-link-local-')
    out = qemu_run.output_file()
    started = time.monotonic()
    problem, dns = run(image, arch, out, tmp, started)
    if problem:
        sys.stdout.write(hello.output(out)[-4000:])
        if dns:
            sys.stdout.write(dns.read_log()[-2000:])
        sys.exit('link_local_qemu FAILED: ' + problem)
    print('link_local_qemu ok: %s, %.1f s' % (arch, time.monotonic() - started))


if __name__ == '__main__':
    main()
