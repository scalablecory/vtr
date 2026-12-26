"""A web for the examples: this machine alone, with names, http and https, and an authority that
the system there trusts (its file is replaced). No query and no byte leaves it, nothing outside it
changes, and it needs no rights (dns's small_network.py).

The https servers are Python's ssl module, which is OpenSSL, with certificates that openssl makes
for this run, valid from now for a day. tls-connect's example has its mail server from here."""
import http.server
import pathlib
import socketserver
import ssl
import subprocess
import sys
import threading

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path[:0] = [str(ROOT / 'tools/netns'), str(ROOT / 'libraries/net/dns/examples')]
import run_dir  # noqa: E402
import small_network  # noqa: E402

AUTHORITIES = '/etc/ssl/certs/ca-certificates.crt'
PORTS = {'http': 80, 'https': 443, 'imaps': 993}
_where = None  # the directory of the certificates, in which the examples run


def _openssl(*arguments):
    subprocess.run(['openssl', *arguments], cwd=_where, check=True, capture_output=True)


def _authority(name):
    _openssl('req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
             '-keyout', f'{name}.key', '-out', f'{name}.pem', '-days', '2',
             '-subj', f'/CN=example {name}', '-addext', 'basicConstraints=critical,CA:true',
             '-addext', 'keyUsage=critical,keyCertSign')


def _context(host, issuer):
    """The server's side of TLS 1.3 for `host`, with a certificate that `issuer` signed."""
    (_where / f'{host}.ext').write_text(f'subjectAltName=DNS:{host}\n')
    _openssl('req', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
             '-keyout', f'{host}.key', '-out', f'{host}.csr', '-subj', f'/CN={host}')
    _openssl('x509', '-req', '-in', f'{host}.csr', '-CA', f'{issuer}.pem', '-CAkey',
             f'{issuer}.key', '-CAcreateserial', '-days', '1', '-extfile', f'{host}.ext',
             '-out', f'{host}.pem')
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_3
    context.load_cert_chain(_where / f'{host}.pem', _where / f'{host}.key')
    return context


def _web_handler(pages):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'
        disable_nagle_algorithm = True

        def do_GET(self):
            status, fields, body = pages.get(self.path, (404, {}, b'there is no such page\n'))
            self.send_response(status)
            for name, value in fields.items():
                self.send_header(name, value)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_POST(self):
            self.rfile.read(int(self.headers['Content-Length']))
            self.do_GET()

        def log_message(self, *_):
            pass
    return Handler


def _line_handler(talk):
    class Handler(socketserver.StreamRequestHandler):
        def handle(self):
            talk(self.rfile, self.wfile)
            self.connection.unwrap()  # its goodbye
    return Handler


class _Server(http.server.ThreadingHTTPServer):
    def handle_error(self, *_):
        pass  # a client that hangs up


def enter(sites):
    """Starts this script again in the network, and there a server for each of `sites`: an origin
    as 'https://name' with its pages, each a path with (status, fields, body), or as
    'imaps://name' with a function that talks to a client over two files. A name that begins with
    'false.' or 'our.' has a certificate of an authority that the system does not trust. The
    examples find that authority as `ours.pem`."""
    global _where
    hosts = {site.split('://')[1]: f'127.0.0.{at}' for at, site in enumerate(sites, 2)}
    small_network.enter({host: [(small_network.A, address)] for host, address in hosts.items()})
    _where = pathlib.Path(run_dir.make('small_web'))
    for name in ('authority', 'ours'):
        _authority(name)
    small_network.put_file(AUTHORITIES, (_where / 'authority.pem').read_text())
    for site, what in sites.items():
        scheme, host = site.split('://')
        handler = _line_handler(what) if scheme == 'imaps' else _web_handler(what)
        server = _Server((hosts[host], PORTS[scheme]), handler)
        if scheme != 'http':
            context = _context(host, 'ours' if host.startswith(('false.', 'our.')) else 'authority')
            server.socket = context.wrap_socket(server.socket, server_side=True,
                                                do_handshake_on_connect=False)
        threading.Thread(target=server.serve_forever, daemon=True).start()


def run(*arguments):
    """Runs the example with the arguments, and shows its command line and all that it says. Where
    there is no io_uring the test is skipped."""
    print('$', pathlib.Path(sys.argv[1]).name, *arguments, flush=True)
    done = subprocess.run([str(pathlib.Path(sys.argv[1]).resolve()), *sys.argv[2:], *arguments],
                          cwd=_where, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          timeout=30, check=False)
    said = done.stdout.decode('utf-8', 'replace')
    print(said, end='', flush=True)
    if 'no sockets: this system' in said:
        print('SKIP: no io_uring', flush=True)
        sys.exit(77)
    return done.returncode
