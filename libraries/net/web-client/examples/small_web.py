"""A web for the examples: this machine alone, with names, http and https, and an authority that
the system there trusts (its file is replaced). No query and no byte leaves it, nothing outside it
changes, and it needs no rights (dns's small_network.py).

The https servers are Python's ssl module, which is OpenSSL, with certificates that openssl makes
for this run, valid from now for a day."""
import http.server
import pathlib
import ssl
import subprocess
import sys
import threading

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path[:0] = [str(ROOT / 'tools/netns'), str(ROOT / 'libraries/net/dns/examples')]
import run_dir  # noqa: E402
import small_network  # noqa: E402

AUTHORITIES = '/etc/ssl/certs/ca-certificates.crt'


def _openssl(where, *arguments):
    subprocess.run(['openssl', *arguments], cwd=where, check=True, capture_output=True)


def _authority(where, name):
    _openssl(where, 'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256',
             '-nodes', '-keyout', f'{name}.key', '-out', f'{name}.pem', '-days', '2',
             '-subj', f'/CN=example {name}', '-addext', 'basicConstraints=critical,CA:true',
             '-addext', 'keyUsage=critical,keyCertSign')


def _context(where, host, issuer):
    """The server's side of TLS 1.3 for `host`, with a certificate that `issuer` signed."""
    (where / f'{host}.ext').write_text(f'subjectAltName=DNS:{host}\n')
    _openssl(where, 'req', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
             '-keyout', f'{host}.key', '-out', f'{host}.csr', '-subj', f'/CN={host}')
    _openssl(where, 'x509', '-req', '-in', f'{host}.csr', '-CA', f'{issuer}.pem', '-CAkey',
             f'{issuer}.key', '-CAcreateserial', '-days', '1', '-extfile', f'{host}.ext',
             '-out', f'{host}.pem')
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_3
    context.load_cert_chain(where / f'{host}.pem', where / f'{host}.key')
    return context


def _handler(pages):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'

        def do_GET(self):
            status, fields, body = pages.get(self.path, (404, {}, b'there is no such page\n'))
            self.send_response(status)
            for name, value in fields.items():
                self.send_header(name, value)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *_):
            pass
    return Handler


class _Server(http.server.ThreadingHTTPServer):
    def handle_error(self, *_):
        pass  # a client that hangs up


def enter(sites):
    """Starts this script again in the network, and there a server for each of `sites`: an origin
    as 'https://name' with its pages, each a path with (status, fields, body). A name that
    begins with 'false.' has a certificate of an authority that nobody trusts."""
    hosts = {site.split('://')[1]: f'127.0.0.{at}' for at, site in enumerate(sites, 2)}
    small_network.enter({host: [(small_network.A, address)] for host, address in hosts.items()})
    where = pathlib.Path(run_dir.make('small_web'))
    for name in ('authority', 'stranger'):
        _authority(where, name)
    small_network.put_file(AUTHORITIES, (where / 'authority.pem').read_text())
    for site, pages in sites.items():
        scheme, host = site.split('://')
        server = _Server((hosts[host], 443 if scheme == 'https' else 80), _handler(pages))
        if scheme == 'https':
            issuer = 'stranger' if host.startswith('false.') else 'authority'
            context = _context(where, host, issuer)
            server.socket = context.wrap_socket(server.socket, server_side=True,
                                                do_handshake_on_connect=False)
        threading.Thread(target=server.serve_forever, daemon=True).start()


def run(*arguments):
    """Runs the example with the arguments, and shows its command line and all that it says."""
    print('$', pathlib.Path(sys.argv[1]).name, *arguments, flush=True)
    done = subprocess.run(sys.argv[1:] + list(arguments), stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, timeout=30, check=False)
    print(done.stdout.decode('utf-8', 'replace'), end='', flush=True)
    return done.returncode
