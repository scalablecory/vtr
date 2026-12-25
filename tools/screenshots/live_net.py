"""--live-net for screenshots.py: hello-web's capture on the live network the host is on,
through QEMU's user-mode network (`-netdev user`: NAT through the host's own connection, no
root, no change to the host). QEMU's DHCP gives the guest its address and QEMU's DNS
forwarder its name server, which asks the host's resolver, so the guest's own lookups of
pool.ntp.org and time.home.arpa get the real addresses and its NTP queries go to the real
servers. No lab namespace, dnsmasq, chronyd, relay or netem: nothing is added to a round
trip. The host reaches the guest only through the forwards of `netdev` (HTTP/1.1 and HTTP/2
on TCP, HTTP/3 on UDP), at 127.0.0.1.

What the user-mode network does not carry: multicast, so mDNS has nobody to answer and the
log shows it advertising; and the LAN's IPv6: QEMU advertises its own site-local prefix
(fec0::/64), from which the guest takes a second IPv6 address. Its tests:
tools/tests/test_screenshots_live_net.py; mutations in tools/tests/screenshots_mutations.json.
"""
import ipaddress
import re
import socket

# hello.cpp's web::ntp names, the pool's and the home network's (RFC 8375): change both.
POOL, LOCAL = 'pool.ntp.org', 'time.home.arpa'
# The guest ports driven from the host, each forwarded from a port of the host's loopback.
FORWARDS = (('tcp', 80), ('tcp', 443), ('udp', 443))
# QEMU's user-mode network: the guest's DHCP net and the guest-side IPv6 prefix. Addresses
# there are the emulator's, not the LAN's, and are kept in the record.
USER_NETS = (ipaddress.ip_network('10.0.2.0/24'), ipaddress.ip_network('fec0::/64'))
# The addresses of a home network, which the record redacts: RFC 1918's, link-local (RFC
# 3927, RFC 4291) and unique local IPv6 (RFC 4193); and site-local IPv6 (RFC 3879) but
# QEMU's.
LAN_NETS = tuple(ipaddress.ip_network(n) for n in (
    '10.0.0.0/8', '172.16.0.0/12', '192.168.0.0/16', '169.254.0.0/16', 'fc00::/7',
    'fe80::/10', 'fec0::/10'))
LAN_WORDS = 'a LAN address'
# The pool sources with an accepted reply that a capture needs, besides LOCAL's.
POOL_SOURCES = 2


def resolve(lookup=socket.getaddrinfo):
    """{name: [IPv4 address, ...]} of POOL and LOCAL by the host's resolver (QEMU's DNS
    forwarder asks the same one), or a RuntimeError naming each name that does not resolve:
    the capture refuses before booting rather than show a lookup failing."""
    found, missing = {}, []
    for name in (POOL, LOCAL):
        try:
            answers = lookup(name, 123, socket.AF_INET, socket.SOCK_DGRAM)
        except OSError as e:
            missing.append('%s (%s)' % (name, e))
            continue
        addresses = list(dict.fromkeys(answer[4][0] for answer in answers))
        if not addresses:
            missing.append('%s (no address)' % name)
            continue
        found[name] = addresses
    if missing:
        raise RuntimeError('--live-net needs both NTP names to resolve on the host first: '
                           + ', '.join(missing))
    return found


def free_port(kind):
    """A port of 127.0.0.1 free now for KIND ('tcp' or 'udp'), as the kernel picks one."""
    sock = socket.socket(socket.AF_INET,
                         socket.SOCK_STREAM if kind == 'tcp' else socket.SOCK_DGRAM)
    try:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]
    finally:
        sock.close()


def ports(pick=free_port):
    """{(kind, guest port): host port} for each of FORWARDS, each host port its own."""
    chosen = {}
    for kind, guest in FORWARDS:
        port = pick(kind)
        if port in chosen.values():
            raise RuntimeError('host port %d picked twice' % port)
        chosen[(kind, guest)] = port
    return chosen


def netdev(forwarded):
    """QEMU's -netdev for the guest's NIC: the user-mode network with FORWARDED
    ({(kind, guest port): host port}) from the host's loopback."""
    return 'user,id=n0,' + ','.join(
        'hostfwd=%s:127.0.0.1:%d-:%d' % (kind, host, guest)
        for (kind, guest), host in sorted(forwarded.items()))


def reach(addr, forwarded):
    """(host, HTTP port, TLS port, QUIC port) at which the host reaches the guest leased
    ADDR: ADDR's own 80, 443 and 443 on a bridged or lab network (FORWARDED None), else
    127.0.0.1's ports FORWARDED ({(kind, guest port): host port}) to them."""
    if forwarded is None:
        return addr, 80, 443, 443
    return ('127.0.0.1', forwarded[('tcp', 80)], forwarded[('tcp', 443)],
            forwarded[('udp', 443)])


def check_sources(ntp, resolved):
    """Refuses (RuntimeError) a --live-net or --live-ntp capture whose /ntp JSON, NTP, lacks
    an accepted reply from LOCAL (one of its addresses in RESOLVED, the host's answers) or
    from POOL_SOURCES pool sources (any other server)."""
    local = {address + ':123' for address in resolved[LOCAL]}
    accepted = [s['server'] for s in ntp['sources'] if s.get('accepted', 0) > 0]
    if not any(server in local for server in accepted):
        raise RuntimeError('live capture needs an accepted %s reply' % LOCAL)
    pool = [server for server in accepted if server not in local]
    if len(pool) < POOL_SOURCES:
        raise RuntimeError('live capture needs accepted replies from %d pool sources, got %d'
                           % (POOL_SOURCES, len(pool)))


_ADDRESS = re.compile(r'\[?([0-9A-Fa-f:]*:[0-9A-Fa-f:.]+|\d{1,3}(?:\.\d{1,3}){3})\]?')


def _lan(text):
    try:
        address = ipaddress.ip_address(text)
    except ValueError:
        return False
    return (any(address in net for net in LAN_NETS) and
            not any(address in net for net in USER_NETS))


def redact(value):
    """VALUE (JSON: dicts, lists, strings) with each address of LAN_NETS that is not QEMU's
    user-mode network's (USER_NETS) replaced by LAN_WORDS: the record keeps that the local
    source was on the LAN, not where."""
    if isinstance(value, dict):
        return {key: redact(item) for key, item in value.items()}
    if isinstance(value, list):
        return [redact(item) for item in value]
    if isinstance(value, str):
        return _ADDRESS.sub(lambda m: LAN_WORDS if _lan(m.group(1)) else m.group(0), value)
    return value


CAPTURES = {
    'live-net': 'the live network through QEMU\'s user-mode network: the guest resolved %s and '
                '%s by the host\'s resolver and queried their real servers, with no lab, relay '
                'or added delay; QEMU\'s DHCP gave its address, and mDNS and the LAN\'s IPv6 '
                'did not reach it' % (POOL, LOCAL),
    'lan-tap': 'the real LAN through a preconfigured TAP (DHCP, DNS, mDNS and NTP)',
    'live-ntp': 'real %s peers and %s through byte-for-byte UDP relays; DHCP and mDNS '
                'remain in the isolated lab' % (POOL, LOCAL),
}


def network(mode, lab_delay_ms):
    """The event log's caption's sentence on the network of MODE ('fixture' or a key of
    CAPTURES): the lab's LAB_DELAY_MS link, or what the live network was. The website
    (examples/website/make_site.py) requires the live-net sentence's "on a live network"
    and "no delay added": change both."""
    if mode == 'fixture':
        return ('The lab\'s link adds a round trip of about %d ms, as a client a wide-area '
                'hop away sees: on the lab\'s LAN every exchange ends in microseconds, and '
                'nothing would be seen in flight.' % lab_delay_ms)
    if mode == 'live-net':
        return ('Taken on a live network, QEMU\'s user-mode network NAT-ing through the '
                'host\'s connection, with no delay added: the guest resolved %s to real pool '
                'servers and %s to the LAN\'s own time server through the host\'s resolver, '
                'and its queries to the pool take real wide-area round trips, the LAN '
                'server\'s a few milliseconds, while a request (from the host, through '
                'QEMU\'s forwards) ends in microseconds and draws as a mark. The user-mode '
                'network carries no multicast and none of the LAN\'s IPv6: mDNS advertises '
                'with nobody to answer, and the second IPv6 address is QEMU\'s own '
                '(fec0::/64).' % (POOL, LOCAL))
    return 'Taken with real NTP servers: docs/README.md\'s "Live capture" says how.'


def capture_note(mode):
    """docs/README.md's paragraph on a live capture of MODE (a key of CAPTURES)."""
    return ('\nLive capture: %s. The final /ntp response and its provenance are in '
            '[ntp-capture.json](ntp-capture.json). No automatic live retries. Retake with '
            '`tools/screenshots/screenshots.py --%s`%s.\n'
            % (CAPTURES[mode], mode, ' IFACE' if mode == 'lan-tap' else ''))


def audit(resolved, ntp, captured_utc):
    """ntp-capture.json's record of a --live-net capture: the network, the host's answers
    for the two names (LAN addresses redacted) and the guest's final /ntp JSON."""
    return {'mode': 'live-net',
            'captured_utc': captured_utc,
            'network': 'QEMU user-mode network: NAT through the host\'s connection, QEMU\'s '
                       'DHCP and its DNS forwarder to the host\'s resolver; no lab, relay '
                       'or added delay',
            'host_resolved': redact(resolved),
            'ntp': redact(ntp)}
