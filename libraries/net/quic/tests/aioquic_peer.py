"""An aioquic peer for quic_interop (interop_test.py runs it with aioquic's Python).

  aioquic_peer.py client PORT CA.pem ALPN PATH...   GET each PATH over HTTP/0.9 on one
                                                    connection; prints "PATH LENGTH SHA256"
                                                    per answer, then "close CODE" if the
                                                    connection failed
  aioquic_peer.py server CERT.pem KEY.pem N         serve HTTP/0.9 (hq-interop) on a
                                                    loopback port (printed first) until N
                                                    requests were answered; `GET /N` gets N
                                                    bytes of byte i = i * 7 + 1 mod 256
"""
import asyncio
import hashlib
import sys

from aioquic.asyncio import QuicConnectionProtocol, connect, serve
from aioquic.quic.configuration import QuicConfiguration
from aioquic.quic.events import ConnectionTerminated, StreamDataReceived


def body_for(path):
    if len(path) > 1 and path[1:].isdigit():
        return bytes((i * 7 + 1) & 0xff for i in range(int(path[1:])))
    return ('hello from aioquic: %s\n' % path).encode()


class Client(QuicConnectionProtocol):
    made = []  # the instances, so a handshake that fails still says how it closed

    def __init__(self, *a, **k):
        super().__init__(*a, **k)
        self.terminated = None
        Client.made.append(self)

    def quic_event_received(self, event):
        if isinstance(event, ConnectionTerminated):
            self.terminated = event
        super().quic_event_received(event)


async def client(port, ca, alpn, paths):
    cfg = QuicConfiguration(is_client=True, alpn_protocols=[alpn], server_name='server.test')
    cfg.load_verify_locations(ca)
    proto = None
    try:
        async with connect('127.0.0.1', port, configuration=cfg, create_protocol=Client,
                           wait_connected=True) as c:
            proto = c
            for p in paths:
                reader, writer = await c.create_stream()
                writer.write(('GET %s\r\n' % p).encode())
                writer.write_eof()
                data = await asyncio.wait_for(reader.read(), 30)
                print(p, len(data), hashlib.sha256(data).hexdigest(), flush=True)
    except Exception as e:  # the handshake failed: say how the peer closed
        print('error', type(e).__name__, e, flush=True)
    if proto is None and Client.made:
        proto = Client.made[-1]
    if proto is not None and proto.terminated is not None:
        print('close 0x%x' % proto.terminated.error_code, flush=True)


class Server(QuicConnectionProtocol):
    answered = 0
    limit = 1
    done = None

    def __init__(self, *a, **k):
        super().__init__(*a, **k)
        self.buf = {}

    def quic_event_received(self, event):
        if isinstance(event, StreamDataReceived):
            b = self.buf.get(event.stream_id, b'') + event.data
            self.buf[event.stream_id] = b
            if event.end_stream:
                line = b.decode(errors='replace').strip()
                path = line[4:] if line.startswith('GET ') else line
                self._quic.send_stream_data(event.stream_id, body_for(path), end_stream=True)
                self.transmit()
                Server.answered += 1
                if Server.answered >= Server.limit and not Server.done.done():
                    # Let the answer leave before stopping.
                    asyncio.get_event_loop().call_later(2.0, Server.done.set_result, True)


async def server(cert, key, n):
    cfg = QuicConfiguration(is_client=False, alpn_protocols=['hq-interop'])
    cfg.load_cert_chain(cert, key)
    Server.limit = n
    Server.done = asyncio.get_event_loop().create_future()
    srv = await serve('127.0.0.1', 0, configuration=cfg, create_protocol=Server)
    print(srv._transport.get_extra_info('sockname')[1], flush=True)
    try:
        await asyncio.wait_for(Server.done, 120)
    finally:
        srv.close()
    print('answered', Server.answered, flush=True)


if __name__ == '__main__':
    if sys.argv[1] == 'client':
        asyncio.run(client(int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5:]))
    else:
        asyncio.run(server(sys.argv[2], sys.argv[3], int(sys.argv[4])))
