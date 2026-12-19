"""Another responder holding hello_web's mDNS name, and what a client then sees of the host
(RFC 6762 9; decision 0108 item 19): the end-to-end form of hello_web_twin's case "after an
mDNS conflict the leaf names vtr-2.local, which a client resolves and verifies"
(examples/hello-web/sim/twin_https.cpp: change both), for hello_qemu_test.py's
--mdns-conflict and hello_mdns_linux_test.py's --conflict.

Rival answers every multicast query naming NAME.local, the host's probes included, with a multicast
response holding NAME.local's A record of its own address (cache-flush set, so unique: 10.2), and a
legacy unicast query (source port not 5353: 6.7) by unicast. It sends from ADDRESS port 5353: the
host's responder drops a response from its own address and port, so on the Linux host, which shares
the namespace's interface, ADDRESS is a second address on it. Python rather than avahi-daemon
claiming the name: it holds the name with no probe or tie-break of its own (nothing about its timing
can lose the name to the host, whether it starts before the host or after the host serves the name),
and avahi would answer with the addresses of the interface it shares with the Linux host, which the
host drops as its own.

It holds the A record alone, over IPv4. A responder owns no A record while it has no IPv4
address, so another's is no conflict to it: the UEFI image, which probes from its IPv6
link-local address at boot, takes the name until its lease comes, then meets the defence
when it probes again with the lease's address. So the rename is the image's last reissue
of the leaf, and a host that renames without reissuing shows (a rival defending the AAAA
records too renames it before the lease, and the lease's reissue would hide that).

check_renamed is the twin's oracle: the host's name is NAME-2.local, resolved by mDNS to
the host; the certificate last printed is the one served, and names DNS:NAME-2.local
alone; a TLS client asking for NAME-2.local (SNI) verifies that leaf by the name, and
GET /cert over it serves its fingerprint; one asking for NAME.local is refused; NAME.local
is the rival's, and the host's responder answers it for nobody.
"""
import http.client
import socket
import ssl
import struct
import subprocess
import threading
import time

import self_signed_check
import tcp_control

GROUP = '224.0.0.251'
PORT = 5353
TTL = 120  # the A record's TTL in a multicast response (RFC 6762 10: host records)
LEGACY_TTL = 10  # at most 10 in a legacy unicast response (6.7)


def read_name(data, pos):
    """(the name at POS in DNS message DATA, lower case without the trailing dot, the
    offset after it), following compression pointers; raises ValueError on a loop."""
    labels, end = [], None
    for _ in range(128):
        n = data[pos]
        if n & 0xc0 == 0xc0:
            end = pos + 2 if end is None else end
            pos = ((n & 0x3f) << 8) | data[pos + 1]
            continue
        if n == 0:
            return '.'.join(labels).lower(), (pos + 1 if end is None else end)
        labels.append(data[pos + 1:pos + 1 + n].decode('ascii', 'replace'))
        pos += 1 + n
    raise ValueError('a name that loops')


def questions(data):
    """The (name, type) of each question of DNS query DATA; [] for a response or a message
    that cannot be read."""
    try:
        _, flags, qd = struct.unpack('!HHH', data[:6])
        if flags & 0x8000:
            return []
        pos, asked = 12, []
        for _ in range(qd):
            name, pos = read_name(data, pos)
            qtype, _ = struct.unpack('!HH', data[pos:pos + 4])
            pos += 4
            asked.append((name, qtype))
        return asked
    except (ValueError, IndexError, struct.error):
        return []


def encode_name(name):
    out = b''
    for label in name.split('.'):
        out += bytes([len(label)]) + label.encode()
    return out + b'\x00'


class Rival:
    """The responder holding NAME.local's A record, ADDRESS, on interface IFACE until stop();
    `answered` counts its multicast responses, `legacy` its unicast ones."""

    def __init__(self, iface, name, address):
        self.name = name + '.local'
        self.address = address
        self.answered = 0
        self.legacy = 0
        # Receives on the group (the port shared by SO_REUSEADDR with the host's responder,
        # avahi-daemon and the test's own listeners).
        self.recv = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.recv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.recv.bind(('', PORT))
        mreqn = struct.pack('4s4si', socket.inet_aton(GROUP), b'\0' * 4,
                            socket.if_nametoindex(iface))  # struct ip_mreqn
        self.recv.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, mreqn)
        self.recv.settimeout(0.2)
        # Sends from ADDRESS port 5353, IP TTL 255 (RFC 6762 11).
        self.send = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.send.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.send.bind((address, PORT))
        self.send.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF,
                             socket.inet_aton(address))
        self.send.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 255)
        self.send.setsockopt(socket.IPPROTO_IP, socket.IP_TTL, 255)
        self.done = False
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _record(self, rrclass, ttl):
        return (encode_name(self.name) + struct.pack('!HHIH', 1, rrclass, ttl, 4) +
                socket.inet_aton(self.address))

    def _run(self):
        while not self.done:
            try:
                data, (source, port) = self.recv.recvfrom(9000)
            except socket.timeout:
                continue
            except OSError:
                return
            asked = [t for n, t in questions(data) if n == self.name and t in (1, 255)]
            if not asked:
                continue
            if port == PORT:
                # A multicast response with the record alone (6: no question, id 0).
                self.send.sendto(struct.pack('!HHHHHH', 0, 0x8400, 0, 1, 0, 0) +
                                 self._record(0x8001, TTL), (GROUP, PORT))
                self.answered += 1
                continue
            # Legacy unicast: the query's id and question echoed, no cache-flush bit.
            (qid,) = struct.unpack('!H', data[:2])
            self.send.sendto(struct.pack('!HHHHHH', qid, 0x8400, 1, 1, 0, 0) +
                             encode_name(self.name) + struct.pack('!HH', asked[0], 1) +
                             self._record(1, LEGACY_TTL), (source, port))
            self.legacy += 1

    def stop(self):
        self.done = True
        self.thread.join()
        self.recv.close()
        self.send.close()


def dig_a(server, name, tries=2):
    """NAME's A records asked of the responder at SERVER (an address; IPv6 without brackets)
    by unicast on port 5353, as dig's short lines; [] when it does not answer (a responder
    is silent about a name it does not hold: RFC 6762 6)."""
    run = subprocess.run(['dig', '+short', '+time=2', '+tries=%d' % tries, '-p', str(PORT),
                          '@' + server, name, 'A'], capture_output=True, text=True, timeout=15)
    # dig prints ";; communications error ..." lines when no answer comes.
    return [line for line in run.stdout.splitlines() if line and not line.startswith(';')]


def dns_names(pem):
    """The DNS names in the subjectAltName of the certificate in PEM file PEM."""
    text = subprocess.run(['openssl', 'x509', '-noout', '-ext', 'subjectAltName', '-in', pem],
                          capture_output=True, text=True).stdout
    return sorted(part.strip()[4:] for part in text.replace('\n', ',').split(',')
                  if part.strip().startswith('DNS:'))


def get_cert(addr, port, ctx, server_name):
    """GET /cert over TLS to ADDR:PORT asking for SERVER_NAME (SNI, and the name the leaf is
    verified by): (status, body)."""
    conn = http.client.HTTPSConnection(addr, port, timeout=20, context=ctx)
    connection = 'TCP tuple unavailable'
    try:
        raw = socket.create_connection((addr, port), timeout=20)
        connection = tcp_control.tuple_of(raw)
        conn.sock = ctx.wrap_socket(raw, server_hostname=server_name)
        conn.request('GET', '/cert', headers={'Host': server_name})
        response = conn.getresponse()
        return response.status, response.read().decode()
    except (OSError, http.client.HTTPException) as error:
        error.vtr_tcp = connection
        raise
    finally:
        conn.close()


def check_renamed(name, addr, port, console, tmp, rival, dig_server, log):
    """The twin's oracle (the module's comment) for the host at ADDR serving HTTPS on PORT,
    CONSOLE() its output so far (holding the certificate lines), RIVAL holding NAME.local,
    DIG_SERVER the host's address that unicast queries reach its responder at: why not, or
    None."""
    import netns  # the caller put tools/netns on the path
    renamed = name + '-2'
    found = netns.mdns_query(renamed, timeout=2.0)
    if found != addr:
        return '%s.local by mDNS: %r, wanted the host %s' % (renamed, found, addr)
    log('%s.local resolves to %s by mDNS' % (renamed, found))
    deadline = time.monotonic() + 10
    while True:
        # The reissue for the lease, or the rename, may not have been printed yet.
        seen = self_signed_check.identity(console())
        trusted = 'no certificate lines on the console'
        if seen:
            trusted = self_signed_check.trust(addr, port, seen[0], tmp)
            if not isinstance(trusted, str):
                break
        if time.monotonic() > deadline:
            return trusted
        time.sleep(0.5)
    pem, ctx = trusted
    names = dns_names(pem)
    if names != [renamed + '.local']:
        return 'the leaf names DNS %r, wanted %s.local alone' % (names, renamed)
    log('the leaf served, %s, names %s.local alone' % (seen[0], renamed))
    ctx.check_hostname = True
    try:
        status, body = get_cert(addr, port, ctx, renamed + '.local')
    except (ssl.SSLError, OSError) as e:
        return 'TLS asking for %s.local: %s [%s]' % (renamed, e,
                                                    getattr(e, 'vtr_tcp', 'TCP tuple unavailable'))
    wanted = 'sha256 %s\npin %s\n' % seen
    if status != 200 or body != wanted:
        return 'GET /cert asking for %s.local: %d %r, wanted 200 %r' % (renamed, status, body,
                                                                        wanted)
    log('TLS asking for %s.local verifies the leaf by name; GET /cert 200' % renamed)
    try:
        get_cert(addr, port, ctx, name + '.local')
        return 'TLS asking for %s.local verified the leaf' % name
    except ssl.SSLCertVerificationError as e:
        log('TLS asking for %s.local refused: %s' % (name, e.verify_message))
    held = netns.mdns_query(name, timeout=2.0)
    if held != rival.address:
        return '%s.local by mDNS: %r, wanted the rival %s' % (name, held, rival.address)
    if dig_a(dig_server, renamed + '.local') != [addr]:
        return 'the host does not answer %s.local with %s' % (renamed, addr)
    still = dig_a(dig_server, name + '.local', tries=1)
    if still:
        return 'the host still answers %s.local: %r' % (name, still)
    log('%s.local is the rival\'s (%d responses), and the host answers only %s.local' % (
        name, rival.answered, renamed))
    return None
