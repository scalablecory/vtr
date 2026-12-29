#!/usr/bin/env python3
"""Writes the seeds of postgres_fuzz (fuzz/corpus/): what an honest server says to the
statements that the target sends, and a few texts. Run it from anywhere; it takes nothing."""
import pathlib
import struct


def message(kind, body=b''):
    return kind.encode() + struct.pack('>I', len(body) + 4) + body


def columns(*named):
    body = struct.pack('>H', len(named))
    for name, number in named:
        body += name.encode() + b'\0' + struct.pack('>IHIHIH', 0, 0, number, 0, 0, 0)
    return message('T', body)


def row(*values):
    body = struct.pack('>H', len(values))
    for value in values:
        body += struct.pack('>i', -1) if value is None else struct.pack('>I', len(value)) + value
    return message('D', body)


def said(kind, **fields):
    return message(kind, b''.join(name.encode() + text.encode() + b'\0'
                                  for name, text in fields.items()) + b'\0')


READY = message('Z', b'I')
PRODUCT = columns(('price', 701), ('id', 23), ('name', 25), ('since', 1184))
LAMP = row(struct.pack('>d', 1.5), struct.pack('>i', 7), b'lamp', None)
OLD_LAMP = row(None, struct.pack('>i', 8), b'old lamp', struct.pack('>q', -5))
PARSED = message('1') + message('t', b'\0\0')
SELECTED = message('C', b'SELECT 1\0')


def talk():
    """The answers to all six statements of the target."""
    out = PARSED + PRODUCT + message('2') + LAMP + OLD_LAMP + message('C', b'SELECT 2\0') + READY
    out += message('2') + LAMP + said('N', S='WARNING', C='01000', M='careful') + SELECTED + READY
    out += message('1') + message('2') + message('C', b'BEGIN\0')
    out += PARSED + PRODUCT + message('2') + LAMP + SELECTED + message('Z', b'T')
    out += said('E', S='ERROR', V='ERROR', C='26000', M='no such statement') + message('Z', b'E')
    out += PARSED + message('n') + message('2') + message('C', b'ROLLBACK\0') + READY
    out += PARSED + message('n') + message('2') + message('C', b'COMMIT\0') + READY
    return out


def start():
    """A sign-in as far as it goes without knowing the client's proof."""
    out = message('R', struct.pack('>I', 10) + b'SCRAM-SHA-256\0\0')
    challenge = b'r=AAAAAAAAAAAAAAAAAAAAmore,s=c2FsdA==,i=16'
    out += message('R', struct.pack('>I', 11) + challenge)
    return out + message('R', struct.pack('>I', 12) + b'v=' + b'A' * 43 + b'=')


def welcome():
    return (message('R', struct.pack('>I', 0)) + message('S', b'server_version\x0016.1\0') +
            message('K', struct.pack('>II', 1, 2)) + READY)


SEEDS = {
    'start_scram': b'\0' + start(),
    'start_trusted': b'\0' + welcome(),
    'start_refused': b'\0' + said('E', S='FATAL', C='28P01', M='wrong password'),
    'talk_all': b'\1' + talk(),
    'talk_ended': b'\1' + PARSED + said('E', S='FATAL', V='FATAL', C='57P01', M='bye'),
    'sign_in': b'\2more,s=c2FsdA==,i=16\0v=' + b'A' * 43 + b'=',
    'statement': b"\3select $1, '$3', E'\\'', $$ $4 $$ /* $5 */ from a where b = $2 -- end",
    'statement_in_transaction': b'\3set local a to 1',
}

if __name__ == '__main__':
    corpus = pathlib.Path(__file__).resolve().parent / 'corpus'
    corpus.mkdir(exist_ok=True)
    for name, content in SEEDS.items():
        (corpus / name).write_bytes(content)
