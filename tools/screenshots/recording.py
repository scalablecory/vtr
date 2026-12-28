"""What screenshots.py's recording of the event log ends with, and what it may hold.

FINALE is the traffic of the last seconds, over new connections that `finale` keeps open
until the last picture is taken: that picture then has each protocol's handshake with its
requests, and operations in flight in the waterfall. The website's words for each line of
hello.cpp point at the rows of that picture (examples/website/lines.toml; its test,
make_site_test.py, holds the rows to FINALE).

check_addresses refuses a recording with a public address of the connection it was taken on.
keep_others is docs/README.md of a run that took the recording alone (--recording). Tests:
tools/tests/test_screenshots_recording.py; mutations: tools/tests/screenshots_mutations.json.
"""
import contextlib
import ipaddress
import json
import re
import subprocess

# As screenshots.py's TRAFFIC, one step after the other, and ('h1s', request): HTTP/1.1 over
# TLS on port 443, on a connection of its own; ('hold', path): the event stream at PATH, on
# the HTTP/2 connection, left open. The Web zone of the last picture has ten rows: the three
# handshakes and these seven. (The console's quiet comes after it, and the waterfall
# shows four seconds: FINALE_PAUSE_S keeps the whole of it in there.)
FINALE = [
    ('h1', ('GET', '/items/1', None, 200, None)),
    ('h1s', ('GET', '/fail', None, 500, None)),
    ('h2', [('GET', '/stability', None, 200, None)]),
    ('hold', '/log'),
    ('h3', [('GET', '/items/2', None, 200, None), ('GET', '/metrics', None, 200, None)]),
    ('h1s', ('POST', '/items', {'name': 'over TLS'}, 201, None)),
]
FINALE_PAUSE_S = 0.2
NOT_TAKEN = 'Not of the run above:'  # how keep_others' paragraph begins


@contextlib.contextmanager
def finale(drive, plain, secure, h2, h3, pause):
    """Runs FINALE through DRIVE (screenshots.drive): PLAIN's and SECURE's HTTP/1.1 requests,
    H2's and H3's; the connections of the first three stay open for as long as the `with`
    lasts."""
    with contextlib.closing(plain), contextlib.closing(secure), contextlib.closing(h2):
        drive(FINALE, plain.request, h2.requests, h3.requests, pause=pause,
              h1s_request=secure.request, hold=h2.hold)
        yield


def host_addresses(run=subprocess.run):
    """The addresses of this machine's interfaces, by `ip`."""
    said = run(['ip', '-j', 'addr'], capture_output=True, text=True, check=True).stdout
    return [each['local'] for link in json.loads(said) for each in link.get('addr_info', [])
            if 'local' in each]


def check_addresses(texts, own):
    """Refuses (RuntimeError) a recording that shows a public address of the connection it was
    taken on. TEXTS are its console and its JSON: the screen's lines are the console's. What
    is known of that connection without asking anybody: OWN, the addresses of this machine's
    interfaces, and the IPv6 addresses that the guest took, with the networks (/64) of the
    IPv6 ones. On QEMU's user-mode network (live_net.py) nothing can bring such an address to
    the guest: its own are the emulator's (10.0.2.15, fec0::), its clients are 10.0.2.2, and
    no answer of DNS or NTP says where it was asked from. A bridged guest (--lan-tap) takes
    its network's. Local addresses, and those of public servers, may be shown."""
    whole = '\n'.join(texts)
    known = own + re.findall(r'IPv6 address ([0-9A-Fa-f:]+)', whole)
    public = [address for address in map(ipaddress.ip_address, known)
              if address.is_global and not getattr(address, 'is_site_local', False)]  # fec0::
    networks = [ipaddress.ip_network((address, 64 if address.version == 6 else 32), strict=False)
                for address in public]
    for word in re.findall(r'[0-9A-Fa-f:.]*[0-9A-Fa-f]', whole):
        for text in {word, word.rpartition(':')[0]}:  # with a port, or alone
            try:
                address = ipaddress.ip_address(text)
            except ValueError:
                continue
            if any(address in network for network in networks):
                # Not the address itself: this message may land in a log that is kept.
                raise RuntimeError('the recording shows a public address of this connection '
                                   '(an IPv%d one): not to be published' % address.version)


def keep_others(text, old, names):
    """docs/README.md's TEXT of a run that took the recording alone, with what OLD, the file
    before it, says of NAMES, the pictures that were not taken: their captions as they
    were, the paragraph of tools/screenshots/error_pages.py, and the day and the build of the
    rest, from OLD's own first lines or from the paragraph this wrote before."""
    kept = [re.search(r'(?m)^- `%s` \(\d+ bytes\): .*$' % re.escape(name), old) for name in names]
    if None in kept:
        raise RuntimeError('docs/README.md has no caption of ' + names[kept.index(None)])
    origin = re.search(r'on \d{4}-\d\d-\d\d, from hello_web on \S+ built at commit \w+'
                       r'(?: with uncommitted changes)?', old[max(0, old.find(NOT_TAKEN)):])
    if origin is None:
        raise RuntimeError('docs/README.md does not say when its pictures were taken')
    errors = re.search(r'(?m)^The two pictures of the error page .*$', old)
    rest = [name for name in names if not (errors and name.startswith('error-page'))]
    end = text.index('\n', text.rindex('\n- `') + 1) + 1
    said = '\n%s %s, taken %s.\n' % (NOT_TAKEN, ', '.join('`%s`' % name for name in rest),
                                     origin[0])
    return (text[:end] + ''.join(line[0] + '\n' for line in kept) + text[end:] + said +
            ('\n' + errors[0] + '\n' if errors else ''))
