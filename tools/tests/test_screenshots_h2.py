"""tools/screenshots/h2.py: the screenshot run's HTTP/2 client, its frames, HPACK
literals and status decoding, and a connection against a scripted server. Mutations:
tools/tests/screenshots_mutations.json."""
import importlib.util
from pathlib import Path
import struct
import unittest

_PATH = Path(__file__).resolve().parents[1] / 'screenshots' / 'h2.py'
_SPEC = importlib.util.spec_from_file_location('vtr_shots_h2', _PATH)
h2 = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(h2)


def server_frame(kind, flags, stream, payload=b''):
    """A frame built here from RFC 9113 4.1, apart from the module's encoder."""
    return struct.pack('>I', len(payload))[1:] + bytes([kind, flags]) + \
        struct.pack('>I', stream) + payload


def literals(block):
    """The (name, value) pairs of a block of plain literals without indexing."""
    pairs, pos = [], 0
    while pos < len(block):
        assert block[pos] == 0, block[pos:]
        name_size, pos = h2.hpack_read_integer(block, pos + 1, 7)
        name = block[pos:pos + name_size].decode()
        pos += name_size
        value_size, pos = h2.hpack_read_integer(block, pos, 7)
        pairs.append((name, block[pos:pos + value_size].decode()))
        pos += value_size
    return pairs


class FakeSocket:
    """Gives the server's bytes in the pieces scripted, and keeps what the client sent."""

    def __init__(self, pieces):
        self.pieces = list(pieces)
        self.sent = b''

    def sendall(self, data):
        self.sent += data

    def recv(self, _):
        return self.pieces.pop(0) if self.pieces else b''


def sent_frames(data):
    """The client's frames after the preface: (kind, flags, stream, payload) each."""
    assert data.startswith(h2.PREFACE)
    data, out = data[len(h2.PREFACE):], []
    while data:
        size = int.from_bytes(data[:3], 'big')
        out.append((data[3], data[4], int.from_bytes(data[5:9], 'big'), data[9:9 + size]))
        data = data[9 + size:]
    return out


class FrameTest(unittest.TestCase):
    def test_the_header_has_length_type_flags_and_stream(self):
        self.assertEqual(h2.frame(h2.HEADERS, 0x5, 3, b'abc'),
                         b'\x00\x00\x03\x01\x05\x00\x00\x00\x03abc')

    def test_the_reserved_bit_is_never_sent(self):
        self.assertEqual(h2.frame(h2.DATA, 0, 0xffffffff)[5:9], b'\x7f\xff\xff\xff')


class HpackTest(unittest.TestCase):
    def test_integers_as_in_rfc_7541_appendix_c1(self):
        self.assertEqual(h2.hpack_integer(10, 5), b'\x0a')
        self.assertEqual(h2.hpack_integer(1337, 5), b'\x1f\x9a\x0a')
        self.assertEqual(h2.hpack_integer(42, 8), b'\x2a')

    def test_a_value_equal_to_the_prefix_limit_continues(self):
        self.assertEqual(h2.hpack_integer(127, 7), b'\x7f\x00')
        self.assertEqual(h2.hpack_integer(126, 7), b'\x7e')

    def test_integers_read_back(self):
        for value in (0, 30, 31, 127, 128, 1337, 300000):
            block = h2.hpack_integer(value, 5, 0xe0)
            self.assertEqual(h2.hpack_read_integer(block, 0, 5), (value, len(block)))

    def test_a_request_is_its_pseudo_fields_then_its_fields(self):
        block = h2.request_block('POST', '/items', 'vtr.local',
                                 fields=[('content-type', 'application/json')])
        self.assertEqual(literals(block), [
            (':method', 'POST'), (':scheme', 'https'), (':path', '/items'),
            (':authority', 'vtr.local'), ('content-type', 'application/json')])

    def test_a_long_value_has_a_multibyte_length(self):
        block = h2.hpack_literal('x', 'v' * 200)
        self.assertEqual(block[:3], b'\x00\x01x')
        self.assertEqual(block[3:5], b'\x7f\x49')
        self.assertEqual(literals(block), [('x', 'v' * 200)])


class StatusTest(unittest.TestCase):
    def test_static_table_entries(self):
        self.assertEqual(h2.response_status(b'\x88'), 200)
        self.assertEqual(h2.response_status(b'\x8d\x0f\x10'), 404)
        self.assertEqual(h2.response_status(b'\x8e'), 500)

    def test_an_indexed_field_that_is_not_a_status(self):
        self.assertIsNone(h2.response_status(b'\x82'))  # :method GET

    def test_literals_with_the_status_name(self):
        self.assertEqual(h2.response_status(b'\x48\x03201'), 201)  # incremental indexing
        self.assertEqual(h2.response_status(b'\x08\x03415'), 415)  # without indexing
        self.assertEqual(h2.response_status(b'\x18\x03503'), 503)  # never indexed

    def test_huffman_coded_values_of_rfc_7541_appendix_c6(self):
        self.assertEqual(h2.response_status(b'\x48\x82\x64\x02'), 302)  # C.6.1
        self.assertEqual(h2.response_status(b'\x48\x83\x64\x0e\xff'), 307)  # C.6.2

    def test_every_digit_decodes(self):
        # '0' to '9' and their codes, from RFC 7541 appendix B, packed MSB first.
        codes = ['00000', '00001', '00010', '011001', '011010', '011011', '011100',
                 '011101', '011110', '011111']
        bits = ''.join(codes)
        bits += '1' * (-len(bits) % 8)
        data = bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8))
        self.assertEqual(h2.huffman_digits(data), b'0123456789')

    def test_huffman_padding_must_be_short_ones(self):
        self.assertIsNone(h2.huffman_digits(b'\x64\x0e\xfe'))  # a zero in the padding
        self.assertIsNone(h2.huffman_digits(b'\x64\x02\xff'))  # eight bits of padding
        self.assertIsNone(h2.huffman_digits(b'\xa0'))  # 'a' is not a digit

    def test_what_is_not_decoded_is_none(self):
        self.assertIsNone(h2.response_status(b'\x41\x03201'))  # :authority's name
        self.assertIsNone(h2.response_status(b'\x48\x02ok'))
        self.assertIsNone(h2.response_status(b'\x48\x03abc'))
        self.assertIsNone(h2.response_status(b'\x48'))
        self.assertIsNone(h2.response_status(b''))

    def test_padding_and_priority_are_stripped(self):
        payload = b'\x02' + b'\x00\x00\x00\x00\x10' + b'\x88' + b'\x00\x00'
        self.assertEqual(h2.header_block(h2.PADDED | h2.PRIORITY, payload), b'\x88')
        self.assertEqual(h2.header_block(h2.PADDED, b'\x01\x88\x00'), b'\x88')
        self.assertEqual(h2.header_block(0, b'\x88'), b'\x88')


class ConnectionTest(unittest.TestCase):
    def test_it_opens_with_the_preface_and_settings(self):
        sock = FakeSocket([])
        h2.Connection(sock, 'vtr.local')
        self.assertEqual(sent_frames(sock.sent), [(h2.SETTINGS, 0, 0, b'')])

    def test_requests_take_odd_streams_and_a_body_ends_its_stream(self):
        sock = FakeSocket([])
        conn = h2.Connection(sock, 'vtr.local')
        self.assertEqual(conn.send('GET', '/'), 1)
        self.assertEqual(conn.send('POST', '/items', b'{}', [('content-type', 'x')]), 3)
        frames = sent_frames(sock.sent)[1:]
        self.assertEqual([(k, f, s) for k, f, s, _ in frames], [
            (h2.HEADERS, h2.END_HEADERS | h2.END_STREAM, 1),
            (h2.HEADERS, h2.END_HEADERS, 3), (h2.DATA, h2.END_STREAM, 3)])
        self.assertEqual(literals(frames[1][3])[-2:],
                         [('content-type', 'x'), ('content-length', '2')])
        self.assertEqual(frames[2][3], b'{}')

    def test_wait_collects_interleaved_streams_from_split_reads(self):
        data = (server_frame(h2.SETTINGS, 0, 0, b'\x00\x03\x00\x00\x00\x64') +
                server_frame(h2.HEADERS, h2.END_HEADERS, 3, b'\x8d') +
                server_frame(h2.HEADERS, h2.END_HEADERS, 1, b'\x88') +
                server_frame(h2.DATA, 0, 1, b'hel') +
                server_frame(h2.DATA, h2.END_STREAM, 3, b'') +
                server_frame(h2.DATA, h2.END_STREAM, 1, b'lo'))
        sock = FakeSocket([data[:5], data[5:20], data[20:]])
        conn = h2.Connection(sock, 'vtr.local')
        conn.next_stream = 5
        self.assertEqual(conn.wait([1, 3]), {1: 200, 3: 404})
        self.assertIn((h2.SETTINGS, h2.ACK, 0, b''), sent_frames(sock.sent))

    def test_a_streams_status_is_known_before_it_ends(self):
        sock = FakeSocket([server_frame(h2.SETTINGS, 0, 0) +
                           server_frame(h2.HEADERS, h2.END_HEADERS, 3, b'\x8d') +
                           server_frame(h2.HEADERS, h2.END_HEADERS, 1, b'\x88')])
        conn = h2.Connection(sock, 'a')
        self.assertEqual((conn.status(1), conn.status(3)), (200, 404))
        self.assertEqual(conn.ended, set())

    def test_a_headers_frame_can_end_the_stream(self):
        sock = FakeSocket([server_frame(h2.HEADERS, h2.END_HEADERS | h2.END_STREAM, 1,
                                        b'\x89')])
        self.assertEqual(h2.Connection(sock, 'a').wait([1]), {1: 204})

    def test_a_ping_is_answered_and_settings_acks_are_not(self):
        sock = FakeSocket([server_frame(h2.SETTINGS, h2.ACK, 0) +
                           server_frame(h2.PING, 0, 0, b'12345678') +
                           server_frame(h2.PING, h2.ACK, 0, b'87654321') +
                           server_frame(h2.HEADERS, 5, 1, b'\x88')])
        h2.Connection(sock, 'a').wait([1])
        self.assertEqual(sent_frames(sock.sent)[1:], [(h2.PING, h2.ACK, 0, b'12345678')])

    def test_a_reset_stream_raises(self):
        sock = FakeSocket([server_frame(h2.RST_STREAM, 0, 1, b'\x00\x00\x00\x07')])
        with self.assertRaisesRegex(ConnectionError, 'stream 1 reset, error code 7'):
            h2.Connection(sock, 'a').wait([1])

    def test_goaway_raises(self):
        sock = FakeSocket([server_frame(h2.GOAWAY, 0, 0, b'\x00\x00\x00\x01\x00\x00\x00\x02')])
        with self.assertRaisesRegex(ConnectionError, 'GOAWAY, error code 2'):
            h2.Connection(sock, 'a').wait([1])

    def test_a_closed_connection_raises(self):
        sock = FakeSocket([server_frame(h2.HEADERS, h2.END_HEADERS, 1, b'\x88')])
        with self.assertRaisesRegex(ConnectionError, 'closed'):
            h2.Connection(sock, 'a').wait([1])

    def test_the_stream_ids_reserved_bit_is_ignored(self):
        sock = FakeSocket([b'\x00\x00\x01\x01\x05\x80\x00\x00\x01\x88'])
        self.assertEqual(h2.Connection(sock, 'a').wait([1]), {1: 200})


if __name__ == '__main__':
    unittest.main()
