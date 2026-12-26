"""A minimal HTTP/2 client (RFC 9113) for the screenshot run's traffic: several requests
over one connection, sent when the run says, so that their log lines interleave with
HTTP/1.1 requests in a set order (curl --parallel sends its requests in one burst).

It sends the connection preface and an empty SETTINGS, acknowledges the server's SETTINGS
and PINGs, and encodes each request's header block with HPACK literals that are neither
indexed nor Huffman-coded (RFC 7541 6.2.2), which every decoder must accept. Of a
response it reads only the status (its first header field: a static-table entry, or a
literal with the :status name and a value, plain or Huffman-coded) and whether the stream
ended; a
RST_STREAM or GOAWAY raises. Responses must fit the initial flow-control window (64 KiB),
as the demo's do.
"""
import struct

PREFACE = b'PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n'
DATA, HEADERS, RST_STREAM, SETTINGS, PING, GOAWAY = 0x0, 0x1, 0x3, 0x4, 0x6, 0x7
END_STREAM, END_HEADERS, ACK, PADDED, PRIORITY = 0x1, 0x4, 0x1, 0x8, 0x20
# The HPACK static table's :status entries (RFC 7541 appendix A, indices 8 to 14).
STATIC_STATUS = {8: 200, 9: 204, 10: 206, 11: 304, 12: 400, 13: 404, 14: 500}


def frame(kind, flags, stream, payload=b''):
    """One frame: the 9-byte header (RFC 9113 4.1), then PAYLOAD."""
    return struct.pack('>I', len(payload))[1:] + bytes([kind, flags]) + \
        struct.pack('>I', stream & 0x7fffffff) + payload


def hpack_integer(value, prefix_bits, first=0):
    """VALUE as an HPACK integer with a PREFIX_BITS-bit prefix (RFC 7541 5.1), the first
    byte's higher bits from FIRST."""
    limit = (1 << prefix_bits) - 1
    if value < limit:
        return bytes([first | value])
    out = bytearray([first | limit])
    value -= limit
    while value >= 128:
        out.append(0x80 | (value & 0x7f))
        value >>= 7
    out.append(value)
    return bytes(out)


def hpack_literal(name, value):
    """A literal field without indexing, with a new name, neither string Huffman-coded."""
    name, value = name.encode(), value.encode()
    return (b'\x00' + hpack_integer(len(name), 7) + name +
            hpack_integer(len(value), 7) + value)


def request_block(method, path, authority, scheme='https', fields=()):
    """The header block of a request: the pseudo-fields, then FIELDS (name, value)."""
    pseudo = [(':method', method), (':scheme', scheme), (':path', path),
              (':authority', authority)]
    return b''.join(hpack_literal(n, v) for n, v in pseudo + list(fields))


def hpack_read_integer(block, pos, prefix_bits):
    """(value, next position) of the HPACK integer at BLOCK[POS]."""
    limit = (1 << prefix_bits) - 1
    value = block[pos] & limit
    pos += 1
    if value < limit:
        return value, pos
    shift = 0
    while True:
        byte = block[pos]
        pos += 1
        value += (byte & 0x7f) << shift
        shift += 7
        if not byte & 0x80:
            return value, pos


def response_status(block):
    """The status of a response's header block (its first field must be :status), or
    None when it is encoded in a way this client does not decode (a Huffman-coded value,
    a dynamic-table entry)."""
    if not block:
        return None
    first = block[0]
    if first & 0x80:  # an indexed field
        index, _ = hpack_read_integer(block, 0, 7)
        return STATIC_STATUS.get(index)
    prefix = 6 if first & 0x40 else 4  # with incremental indexing, or without / never
    index, pos = hpack_read_integer(block, 0, prefix)
    if index not in STATIC_STATUS or pos >= len(block):
        return None
    coded = block[pos] & 0x80
    size, pos = hpack_read_integer(block, pos, 7)
    text = block[pos:pos + size]
    if coded:
        text = huffman_digits(text)
    return int(text) if text is not None and len(text) == 3 and text.isdigit() else None


def huffman_digits(data):
    """DATA's Huffman-coded string (RFC 7541 appendix B) when it is all digits, as bytes:
    '0' to '2' are the 5-bit codes 0 to 2, '3' to '9' the 6-bit codes 0x19 to 0x1f, and
    the padding is fewer than 8 one bits. None for anything else."""
    bits = ''.join(format(byte, '08b') for byte in data)
    out, pos = bytearray(), 0
    while len(bits) - pos >= 5:
        if int(bits[pos:pos + 5], 2) <= 2:
            out.append(ord('0') + int(bits[pos:pos + 5], 2))
            pos += 5
        elif len(bits) - pos >= 6 and 0x19 <= int(bits[pos:pos + 6], 2) <= 0x1f:
            out.append(ord('3') + int(bits[pos:pos + 6], 2) - 0x19)
            pos += 6
        else:
            break
    rest = bits[pos:]
    return bytes(out) if len(rest) < 8 and rest == '1' * len(rest) else None


def header_block(flags, payload):
    """A HEADERS frame's field block: PAYLOAD without its padding (PADDED) and priority
    fields (PRIORITY), RFC 9113 6.2."""
    start, end = 0, len(payload)
    if flags & PADDED:
        start, end = 1, end - payload[0]
    if flags & PRIORITY:
        start += 5
    return payload[start:end]


class Connection:
    """An HTTP/2 connection over SOCK (a connected socket, TLS with ALPN h2 already
    agreed), to AUTHORITY."""

    def __init__(self, sock, authority):
        self.sock = sock
        self.authority = authority
        self.next_stream = 1
        self.statuses = {}  # stream: its status, once its headers arrived
        self.ended = set()  # the streams the server ended
        self.pending = b''  # bytes read past the last whole frame
        sock.sendall(PREFACE + frame(SETTINGS, 0, 0))

    def send(self, method, path, body=None, fields=()):
        """Opens a stream for the request and sends it, without waiting: its id."""
        stream = self.next_stream
        self.next_stream += 2
        fields = list(fields)
        if body is not None:
            fields.append(('content-length', str(len(body))))
        block = request_block(method, path, self.authority, fields=fields)
        flags = END_HEADERS | (END_STREAM if body is None else 0)
        out = frame(HEADERS, flags, stream, block)
        if body is not None:
            out += frame(DATA, END_STREAM, stream, body)
        self.sock.sendall(out)
        return stream

    def read_frame(self):
        """The next frame from the server as (kind, flags, stream, payload)."""
        while True:
            if len(self.pending) >= 9:
                size = int.from_bytes(self.pending[:3], 'big')
                if len(self.pending) >= 9 + size:
                    head, self.pending = self.pending[:9 + size], self.pending[9 + size:]
                    stream = int.from_bytes(head[5:9], 'big') & 0x7fffffff
                    return head[3], head[4], stream, head[9:]
            got = self.sock.recv(65536)
            if not got:
                raise ConnectionError('the server closed the connection')
            self.pending += got

    def take_frame(self):
        """Reads a frame and does what it asks."""
        kind, flags, stream, payload = self.read_frame()
        if kind == SETTINGS and not flags & ACK:
            self.sock.sendall(frame(SETTINGS, ACK, 0))
        elif kind == PING and not flags & ACK:
            self.sock.sendall(frame(PING, ACK, 0, payload))
        elif kind == GOAWAY:
            raise ConnectionError('GOAWAY, error code %d' %
                                  int.from_bytes(payload[4:8], 'big'))
        elif kind == RST_STREAM:
            raise ConnectionError('stream %d reset, error code %d' %
                                  (stream, int.from_bytes(payload[:4], 'big')))
        elif kind == HEADERS and stream not in self.statuses:
            self.statuses[stream] = response_status(header_block(flags, payload))
        if kind in (HEADERS, DATA) and flags & END_STREAM:
            self.ended.add(stream)

    def wait(self, streams):
        """Reads frames until every stream of STREAMS ended: {stream: status}."""
        while not set(streams) <= self.ended:
            self.take_frame()
        return {stream: self.statuses.get(stream) for stream in streams}

    def status(self, stream):
        """Reads frames until STREAM's headers are there, and leaves it open: its status."""
        while stream not in self.statuses:
            self.take_frame()
        return self.statuses[stream]
