"""An aioquic peer for quic_interop (interop_test.py runs it with aioquic's Python).

  aioquic_peer.py client PORT CA.pem ALPN [OPTIONS] PATH...
        GET each PATH over HTTP/0.9 on one connection; prints "PATH LENGTH SHA256" per
        answer, "tls resumed R hello_retry H" once connected, then "close CODE" if the
        connection failed
  aioquic_peer.py server CERT.pem KEY.pem N [OPTIONS]
        serve HTTP/0.9 (hq-interop) on a loopback port (printed first) until N requests
        were answered; `GET /N` gets N bytes of byte i = i * 7 + 1 mod 256; then prints
        "answered N resumed R hello_retries H"

OPTIONS:
  --resume        client: connect a second time with the ticket of the first (each prints
                  its lines); server: issue tickets and accept them
  --groups G,...  the TLS groups (p256, p384, x25519, x448, mlkem) in order of preference;
                  key shares go for the first two (aioquic), so a peer that supports only a
                  later one asks for it with a HelloRetryRequest
  --retry         server: validate every client address with a Retry first
"""
import asyncio
import hashlib
import sys

from aioquic import tls
from aioquic.asyncio import QuicConnectionProtocol, connect, serve
from aioquic.quic.configuration import QuicConfiguration
from aioquic.quic.events import ConnectionTerminated, StreamDataReceived

GROUPS = {'p256': tls.Group.SECP256R1, 'p384': tls.Group.SECP384R1, 'x25519': tls.Group.X25519,
          'x448': tls.Group.X448, 'mlkem': tls.Group.X25519MLKEM768}


def take_options(args):
    opts = {'resume': False, 'retry': False, 'groups': None}
    rest = []
    i = 0
    while i < len(args):
        if args[i] == '--resume':
            opts['resume'] = True
        elif args[i] == '--retry':
            opts['retry'] = True
        elif args[i] == '--groups':
            opts['groups'] = [GROUPS[g] for g in args[i + 1].split(',')]
            i += 1
        else:
            rest.append(args[i])
        i += 1
    return opts, rest


def use_groups(groups):
    # aioquic has no setting for its groups: every TLS context made from now on gets these.
    if groups is None:
        return
    init = tls.Context.__init__

    def patched(self, *a, **k):
        init(self, *a, **k)
        self._supported_groups = list(groups)

    tls.Context.__init__ = patched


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


async def client_once(port, ca, alpn, paths, ticket, tickets):
    cfg = QuicConfiguration(is_client=True, alpn_protocols=[alpn], server_name='server.test')
    cfg.load_verify_locations(ca)
    cfg.session_ticket = ticket
    proto = None
    Client.made.clear()
    try:
        async with connect('127.0.0.1', port, configuration=cfg, create_protocol=Client,
                           session_ticket_handler=tickets.append, wait_connected=True) as c:
            proto = c
            t = c._quic.tls
            print('tls resumed %d hello_retry %d' % (t.session_resumed, t.hello_retry_requested),
                  flush=True)
            for p in paths:
                reader, writer = await c.create_stream()
                writer.write(('GET %s\r\n' % p).encode())
                writer.write_eof()
                data = await asyncio.wait_for(reader.read(), 30)
                print(p, len(data), hashlib.sha256(data).hexdigest(), flush=True)
            # The server's ticket comes after the handshake; give it a moment.
            for _ in range(50):
                if tickets:
                    break
                await asyncio.sleep(0.02)
    except Exception as e:  # the handshake failed: say how the peer closed
        print('error', type(e).__name__, e, flush=True)
    if proto is None and Client.made:
        proto = Client.made[-1]
    if proto is not None and proto.terminated is not None:
        print('close 0x%x' % proto.terminated.error_code, flush=True)


async def client(port, ca, alpn, args):
    opts, paths = take_options(args)
    use_groups(opts['groups'])
    tickets = []
    await client_once(port, ca, alpn, paths, None, tickets)
    if opts['resume']:
        if not tickets:
            print('error no ticket', flush=True)
            return
        print('ticket %d bytes' % len(tickets[-1].ticket), flush=True)
        await client_once(port, ca, alpn, paths, tickets[-1], [])


class Server(QuicConnectionProtocol):
    answered = 0
    resumed = 0
    hello_retries = 0
    limit = 1
    done = None
    live = set()  # connections not yet terminated

    def __init__(self, *a, **k):
        super().__init__(*a, **k)
        self.buf = {}
        self.counted = False

    def quic_event_received(self, event):
        t = getattr(self._quic, 'tls', None)
        if not self.counted and t is not None and t.state == tls.State.SERVER_POST_HANDSHAKE:
            self.counted = True
            Server.resumed += 1 if t.session_resumed else 0
            Server.hello_retries += 1 if t.hello_retry_requested else 0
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
                    # The client closes once it has the whole answer; stop then (closing
                    # the server earlier would cut an answer a slow client is still
                    # reading). The timer is a backstop for a client that never closes.
                    asyncio.get_event_loop().call_later(30.0, Server.finish)
        if isinstance(event, ConnectionTerminated):
            Server.live.discard(self)
            if Server.answered >= Server.limit and not Server.live:
                Server.finish()

    def connection_made(self, transport):
        super().connection_made(transport)
        Server.live.add(self)

    @staticmethod
    def finish():
        if not Server.done.done():
            Server.done.set_result(True)


async def server(cert, key, n, args):
    opts, _ = take_options(args)
    use_groups(opts['groups'])
    cfg = QuicConfiguration(is_client=False, alpn_protocols=['hq-interop'])
    cfg.load_cert_chain(cert, key)
    Server.limit = n
    Server.done = asyncio.get_event_loop().create_future()
    store = {}
    extra = {}
    if opts['resume']:
        extra = {'session_ticket_fetcher': lambda label: store.pop(label, None),
                 'session_ticket_handler': lambda t: store.__setitem__(t.ticket, t)}
    srv = await serve('127.0.0.1', 0, configuration=cfg, create_protocol=Server,
                      retry=opts['retry'], **extra)
    print(srv._transport.get_extra_info('sockname')[1], flush=True)
    try:
        await asyncio.wait_for(Server.done, 120)
    finally:
        srv.close()
    print('answered %d resumed %d hello_retries %d' %
          (Server.answered, Server.resumed, Server.hello_retries), flush=True)


if __name__ == '__main__':
    if sys.argv[1] == 'client':
        asyncio.run(client(int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5:]))
    else:
        asyncio.run(server(sys.argv[2], sys.argv[3], int(sys.argv[4]), sys.argv[5:]))
