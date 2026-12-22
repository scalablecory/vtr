"""An HTTP/3 client over aioquic, which hello_linux_test.py and hello_qemu_test.py run
with aioquic's Python (~/.local/opt/aioquic-1.9.3).

  h3_client.py HOST PORT [--pin PIN] PATH...
        GET each PATH over HTTP/3 (ALPN h3) on one QUIC connection, all at once (a PATH of
        the form TARGET|TYPE asks TARGET with `Accept: TYPE`); prints
        "PATH STATUS LENGTH SHA256" per answer in the order given, then "alpn ALPN" and
        "pin PIN" (the leaf key's pin: base64 SHA-256 of its SubjectPublicKeyInfo). With
        --pin the connection is refused unless the leaf's key has that pin (the host's
        certificate is self-signed); without, any leaf is accepted. Prints "close CODE
        REASON" and exits 1 when the connection fails, 2 when the arguments are wrong.
"""
import asyncio
import base64
import hashlib
import ssl
import sys

from aioquic.asyncio import QuicConnectionProtocol, connect
from aioquic.h3.connection import H3_ALPN, H3Connection
from aioquic.h3.events import DataReceived, HeadersReceived
from aioquic.quic.configuration import QuicConfiguration
from aioquic.quic.events import ConnectionTerminated
from cryptography.hazmat.primitives import serialization


class Client(QuicConnectionProtocol):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self.h3 = H3Connection(self._quic)
        self.waiting = {}
        self.answers = {}
        self.closed = None

    def get(self, authority, path):
        stream = self._quic.get_next_available_stream_id()
        target, _, accept = path.partition('|')
        headers = [(b':method', b'GET'), (b':scheme', b'https'),
                   (b':authority', authority.encode()), (b':path', target.encode())]
        if accept:
            headers.append((b'accept', accept.encode()))
        self.h3.send_headers(stream, headers, end_stream=True)
        future = asyncio.get_running_loop().create_future()
        self.waiting[stream] = future
        self.answers[stream] = {'status': 0, 'body': b''}
        self.transmit()
        return future

    def quic_event_received(self, event):
        if isinstance(event, ConnectionTerminated):
            self.closed = (event.error_code, event.reason_phrase)
            for future in self.waiting.values():
                if not future.done():
                    future.set_result(None)
        for h3_event in self.h3.handle_event(event):
            answer = self.answers.get(h3_event.stream_id)
            if answer is None:
                continue
            if isinstance(h3_event, HeadersReceived):
                for name, value in h3_event.headers:
                    if name == b':status':
                        answer['status'] = int(value)
            elif isinstance(h3_event, DataReceived):
                answer['body'] += h3_event.data
            if getattr(h3_event, 'stream_ended', False):
                future = self.waiting[h3_event.stream_id]
                if not future.done():
                    future.set_result(answer)


def leaf_pin(protocol):
    cert = protocol._quic.tls._peer_certificate
    spki = cert.public_key().public_bytes(serialization.Encoding.DER,
                                          serialization.PublicFormat.SubjectPublicKeyInfo)
    return base64.b64encode(hashlib.sha256(spki).digest()).decode()


async def run(host, port, pin, paths):
    config = QuicConfiguration(is_client=True, alpn_protocols=H3_ALPN)
    config.verify_mode = ssl.CERT_NONE  # self-signed: checked by pin below
    config.server_name = 'vtr.local'
    try:
        async with connect(host, port, configuration=config, create_protocol=Client,
                           wait_connected=True) as client:
            got = leaf_pin(client)
            if pin is not None and got != pin:
                print(f'close pin {got}', flush=True)
                return 1
            authority = f'[{host}]:{port}' if ':' in host else f'{host}:{port}'
            futures = [client.get(authority, path) for path in paths]
            answers = await asyncio.wait_for(asyncio.gather(*futures), 30)
            if client.closed is not None:
                print(f'close {client.closed[0]} {client.closed[1]}', flush=True)
                return 1
            for path, answer in zip(paths, answers):
                body = answer['body']
                print(f'{path} {answer["status"]} {len(body)} {hashlib.sha256(body).hexdigest()}')
            print(f'alpn {client._quic.tls.alpn_negotiated}')
            print(f'pin {got}', flush=True)
            return 0
    except (ConnectionError, asyncio.TimeoutError) as e:
        print(f'close 0 {type(e).__name__}', flush=True)
        return 1


def main():
    args = sys.argv[1:]
    pin = None
    if len(args) >= 2 and '--pin' in args:
        at = args.index('--pin')
        pin = args[at + 1].removeprefix('sha256//')  # as the host prints it, curl's form
        del args[at:at + 2]
    if len(args) < 3:
        print(__doc__, file=sys.stderr)
        return 2
    return asyncio.run(run(args[0], int(args[1]), pin, args[2:]))


if __name__ == '__main__':
    sys.exit(main())
