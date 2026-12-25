"""screenshots.py's clients of the booted image: HTTP/1.1 (Http1), HTTP/2 over TLS (Http2,
on h2.py), HTTP/3 over QUIC (Http3, aioquic's client through
examples/hello-web/tests/h3_fetch.py) and a held event stream (HeldStream). Each takes the
host and port at which the image is reached: its own address and ports in the lab or on a
bridged LAN, the loopback's forwards on QEMU's user-mode network (live_net.py). Their tests
are tools/tests/test_screenshots.py's; screenshots.py puts h3_fetch's directory on the path
before importing this."""
import http.client
import json
import socket
import ssl

import h2
import h3_fetch

HOST = 'vtr.local'  # the Host the requests name: hello.cpp's web::mdns name


class Http1:
    """HTTP/1.1 requests on one kept-alive connection to ADDR's PORT (the guest's 80, or the
    host's forward to it)."""

    def __init__(self, addr, port=80):
        self.conn = http.client.HTTPConnection(addr, port, timeout=20)

    def request(self, method, path, body):
        fields = {'Host': HOST, 'Accept': 'text/html'}
        data = None
        if body is not None:
            data = json.dumps(body).encode()
            fields['Content-Type'] = 'application/json'
        self.conn.request(method, path, body=data, headers=fields)
        response = self.conn.getresponse()
        return response.status, response.read().decode('utf-8', 'replace')


class Http2:
    """HTTP/2 requests as streams of one connection to ADDR's TCP PORT (the guest's 443, or
    the host's forward to it), opened at the first call. The certificate is checked by its
    fingerprint, FINGERPRINT(der) against WANTED (the one the console printed), on that
    connection's own handshake: a second handshake to fetch it would put a line of its own
    on the screen."""

    def __init__(self, addr, wanted, fingerprint, port=443):
        self.addr, self.wanted, self.fingerprint, self.conn = addr, wanted, fingerprint, None
        self.port = port

    def requests(self, batch):
        if self.conn is None:
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
            context.check_hostname = False
            context.verify_mode = ssl.CERT_NONE  # checked by its fingerprint below
            context.minimum_version = ssl.TLSVersion.TLSv1_3
            context.set_alpn_protocols(['h2'])
            raw = socket.create_connection((self.addr, self.port), timeout=20)
            sock = context.wrap_socket(raw)
            got = self.fingerprint(sock.getpeercert(binary_form=True))
            if got != self.wanted:
                raise RuntimeError('the certificate is %s, the console printed %s' %
                                   (got, self.wanted))
            if sock.selected_alpn_protocol() != 'h2':
                raise RuntimeError('ALPN chose %r, not h2' % sock.selected_alpn_protocol())
            self.conn = h2.Connection(sock, HOST)
        streams = []
        for method, path, body in batch:
            fields = [('accept', 'application/json')]
            data = None
            if body is not None:
                data = json.dumps(body).encode()
                fields.append(('content-type', 'application/json'))
            streams.append(self.conn.send(method, path, data, fields))
        statuses = self.conn.wait(streams)
        return [statuses[s] for s in streams]


class Http3:
    """HTTP/3 GETs, each batch at once on a QUIC connection of its own to ADDR's UDP PORT
    (the guest's 443, or the host's forward to it; h3_fetch.fetch: h3_client.py run by
    INTERPRETER, aioquic's Python), the leaf's key pinned to PIN, the one the console
    printed. Each asks for JSON, as Http2 does; a batch names each path once (the client's
    answers are by path)."""

    def __init__(self, addr, pin, interpreter, fetch=h3_fetch.fetch, port=443):
        self.addr, self.pin, self.interpreter, self.fetch = addr, pin, interpreter, fetch
        self.port = port

    def requests(self, batch):
        paths = []
        for method, path, body in batch:
            if method != 'GET' or body is not None:
                raise RuntimeError('h3 %s %s: the HTTP/3 client sends only GETs' % (method, path))
            paths.append(path + '|application/json')
        if len(set(paths)) != len(paths):
            raise RuntimeError('h3: a path twice in one batch: %r' % [p for _, p, _ in batch])
        answers, why = self.fetch(self.interpreter, self.addr, self.port, self.pin, paths)
        if why:
            raise RuntimeError('h3: %s' % why)
        return [answers[p][0] for p in paths]


class HeldStream:
    """GET PATH on ADDR's PORT (the guest's 80, or the host's forward to it), its response
    head read and its body left unread, for as long as the `with` lasts; closed at its end.
    A status other than 200 is a RuntimeError."""

    def __init__(self, addr, path, connect=http.client.HTTPConnection, port=80):
        self.addr, self.path, self.connect, self.conn = addr, path, connect, None
        self.port = port

    def __enter__(self):
        self.conn = self.connect(self.addr, self.port, timeout=20)
        self.conn.request('GET', self.path, headers={'Accept': 'text/event-stream'})
        status = self.conn.getresponse().status
        if status != 200:
            self.conn.close()
            raise RuntimeError('GET %s: %d' % (self.path, status))
        return self

    def __exit__(self, *exc):
        self.conn.close()
        return False
