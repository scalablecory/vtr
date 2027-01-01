"""A client of HTTP/2 over TLS that takes no byte of an answer's body, for the tests of a server's
end: it has given the server a window of 0 (RFC 9113 6.9.2), so the answer waits for as long as the
server lets it. The server is the test's own, on loopback: its certificate is not checked."""
import socket
import ssl
import struct

PREFACE = b'PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n'
DATA, HEADERS, SETTINGS, GOAWAY = 0x0, 0x1, 0x4, 0x7
END_STREAM, END_HEADERS = 0x1, 0x4
INITIAL_WINDOW_SIZE = 0x4


def frame(kind, flags, stream, payload=b''):
    """One frame (RFC 9113 4.1)."""
    return struct.pack('>I', len(payload))[1:] + bytes([kind, flags]) + struct.pack(
        '>I', stream) + payload


def exactly(tls, size):
    """The next `size` bytes, or a RuntimeError."""
    data = b''
    while len(data) < size:
        more = tls.recv(size - len(data))
        if not more:
            raise RuntimeError('the server closed before its answer')
        data += more
    return data


def connect(host, port, name='localhost'):
    """A TLS socket on which the server has sent the head of its answer to GET /, and has its body
    waiting. A RuntimeError when it does not choose h2, sends a part of the body, or has none."""
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.check_hostname = False
    context.verify_mode = ssl.CERT_NONE
    context.set_alpn_protocols(['h2'])
    tls = context.wrap_socket(socket.create_connection((host, port), timeout=10))
    try:
        if tls.selected_alpn_protocol() != 'h2':
            raise RuntimeError('ALPN chose %r' % tls.selected_alpn_protocol())
        # :method GET, :scheme https, :path /, :authority (RFC 7541, appendix A).
        block = bytes([0x82, 0x87, 0x84, 0x41, len(name)]) + name.encode('ascii')
        tls.sendall(PREFACE + frame(SETTINGS, 0, 0, struct.pack('>HI', INITIAL_WINDOW_SIZE, 0)) +
                    frame(HEADERS, END_STREAM | END_HEADERS, 1, block))
        while True:
            head = exactly(tls, 9)
            exactly(tls, struct.unpack('>I', b'\0' + head[:3])[0])
            if head[3] in (DATA, GOAWAY):
                raise RuntimeError('a frame of type %d before the head' % head[3])
            if head[3] == HEADERS:
                if head[4] & END_STREAM:
                    raise RuntimeError('an answer without a body')
                return tls
    except BaseException:
        tls.close()
        raise
