"""The ALTSVC frames (RFC 7838 4) an HTTP/2 server sends, read raw: curl ignores them (it reads
the Alt-Svc field alone), so the hello-web host tests (h3_fetch.check_host) open a TLS
connection with ALPN "h2" themselves, send one GET, and collect every ALTSVC frame until the
response's END_STREAM. The certificate is not verified: the tests pin it elsewhere."""
import os
import socket
import ssl
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import self_signed_check  # noqa: E402

PREFACE = b'PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n'
DATA, HEADERS, RST_STREAM, SETTINGS, GOAWAY, ALTSVC = 0x0, 0x1, 0x3, 0x4, 0x7, 0xa
END_STREAM, END_HEADERS, ACK = 0x1, 0x4, 0x1


def frame(kind, flags, stream, payload=b''):
    """One frame: the 9-octet header (RFC 9113 4.1), then `payload`."""
    return struct.pack('>I', len(payload))[1:] + bytes([kind, flags]) + struct.pack(
        '>I', stream) + payload


def get_block(authority):
    """A field block for GET / over https at `authority` (RFC 7541): :method GET, :scheme
    https and :path / from the static table, :authority a literal of its indexed name."""
    value = authority.encode('ascii')
    if len(value) > 126:
        raise ValueError('authority longer than one length octet')
    return bytes([0x82, 0x87, 0x84, 0x41, len(value)]) + value


def parse_altsvc(payload):
    """(origin, value) from an ALTSVC payload, or None when it is shorter than it says."""
    if len(payload) < 2:
        return None
    length = struct.unpack('>H', payload[:2])[0]
    if len(payload) < 2 + length:
        return None
    return (payload[2:2 + length].decode('latin-1'), payload[2 + length:].decode('latin-1'))


def fetch(host, port, authority, timeout_s=10):
    """([(stream, origin, value)] of each ALTSVC frame, the response's frame types on stream 1
    in order), from one GET / of `authority` over HTTP/2 at `host` `port`; raises OSError on a
    connection failure and RuntimeError when the server does not choose h2, sends an ALTSVC
    frame after the response began, or ends the connection before the response's end."""
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.check_hostname = False
    context.verify_mode = ssl.CERT_NONE
    context.set_alpn_protocols(['h2'])
    self_signed_check.h2_runs += 1  # one HTTP/2 connection, as a curl run over HTTP/2
    with socket.create_connection((host, port), timeout=timeout_s) as raw:
        with context.wrap_socket(raw, server_hostname=None) as tls:
            if tls.selected_alpn_protocol() != 'h2':
                raise RuntimeError('ALPN chose %r' % tls.selected_alpn_protocol())
            tls.sendall(PREFACE + frame(SETTINGS, 0, 0) +
                        frame(HEADERS, END_STREAM | END_HEADERS, 1, get_block(authority)))
            return read_frames(tls)


def read_frames(tls):
    """fetch's result from the frames `tls` delivers (each SETTINGS acknowledged)."""
    altsvc, response, data = [], [], b''
    while True:
        while len(data) >= 9:
            length = struct.unpack('>I', b'\0' + data[:3])[0]
            if len(data) < 9 + length:
                break
            kind, flags = data[3], data[4]
            stream = struct.unpack('>I', data[5:9])[0] & 0x7fffffff
            payload = data[9:9 + length]
            data = data[9 + length:]
            if kind == ALTSVC:
                parsed = parse_altsvc(payload)
                if parsed is None:
                    raise RuntimeError('an ALTSVC frame shorter than its origin length')
                if response:
                    raise RuntimeError('an ALTSVC frame after the response began')
                altsvc.append((stream,) + parsed)
            elif kind == SETTINGS and not flags & ACK:
                tls.sendall(frame(SETTINGS, ACK, 0))
            elif kind == GOAWAY:
                raise RuntimeError('GOAWAY before the response ended')
            elif stream == 1:
                response.append(kind)
                if kind == RST_STREAM or (kind in (DATA, HEADERS) and flags & END_STREAM):
                    return altsvc, response
        chunk = tls.recv(65536)
        if not chunk:
            raise RuntimeError('the connection closed before the response ended')
        data += chunk


def origin_of(host, port):
    """The origin an ALTSVC frame names for a request of `host` at `port` (an address: an
    IPv6 one in brackets; no port when it is 443)."""
    name = '[%s]' % host if ':' in host else host
    return 'https://' + name + ('' if port == 443 else ':%d' % port)


def authority_of(host, port):
    """The :authority of a request of `host` at `port`."""
    return ('[%s]' % host if ':' in host else host) + ':%d' % port


def check(host, port, value):
    """Why HTTP/2 at `host` `port` does not send one ALTSVC frame on stream 0 naming its
    origin and `value` before the response's HEADERS, or None."""
    altsvc, response = fetch(host, port, authority_of(host, port))
    wanted = [(0, origin_of(host, port), value)]
    if altsvc != wanted:
        return 'ALTSVC frames %r, wanted %r' % (altsvc, wanted)
    if not response or response[0] != HEADERS:
        return 'the response on stream 1: frame types %r' % response
    return None
