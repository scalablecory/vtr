#!/usr/bin/env python3
"""Writes the TLS fuzz seed corpora from the RFC 8448 vectors file
(libraries/security/tls/tests/vectors/rfc8448.txt):

  RECORD_DIR     every complete record of each section, one file per record, plus each
                 section's records concatenated (the stream the record fuzzer reads)
  HANDSHAKE_DIR  every handshake message and every handshake record payload (flights),
                 each behind a leading byte (the fuzzer's record-cut step: 0xff, whole)

    tools/crypto-vectors/tls_seeds.py rfc8448.txt RECORD_DIR HANDSHAKE_DIR
"""
import os
import sys


def steps(path):
    section, cur = None, {}
    for line in open(path, encoding='ascii'):
        line = line.strip()
        if line.startswith('#'):
            continue
        if not line:
            if cur:
                yield section, cur
            cur = {}
            continue
        if line.startswith('['):
            section = line[1:-1].split('=')[1].strip()
            continue
        k, _, v = line.partition(' =')
        cur[k.strip()] = v.strip()
    if cur:
        yield section, cur


def main(argv):
    if len(argv) != 4:
        print(__doc__)
        return 2
    rec_dir, hs_dir = argv[2], argv[3]
    os.makedirs(rec_dir, exist_ok=True)
    os.makedirs(hs_dir, exist_ok=True)
    streams, nrec, nhs = {}, 0, 0
    for section, s in steps(argv[1]):
        text = s.get('step', '')
        if 'complete record' in s:
            r = bytes.fromhex(s['complete record'])
            with open(os.path.join(rec_dir, 'rfc8448-%s-%02d' % (section, nrec)), 'wb') as f:
                f.write(r)
            streams[section] = streams.get(section, b'') + r
            nrec += 1
            if 'handshake record' in text:
                with open(os.path.join(hs_dir, 'flight-%s-%02d' % (section, nhs)), 'wb') as f:
                    f.write(b'\xff' + bytes.fromhex(s['payload']))
                nhs += 1
        elif 'handshake message' in text:
            for k, v in s.items():
                if k != 'step':
                    m = bytes.fromhex(v)
                    with open(os.path.join(hs_dir, 'msg-%s-%02d' % (section, nhs)), 'wb') as f:
                        f.write(b'\x07' + m)
                    nhs += 1
    for section, data in streams.items():
        with open(os.path.join(rec_dir, 'stream-%s' % section), 'wb') as f:
            f.write(data)
    print('%d records, %d streams, %d handshake seeds' % (nrec, len(streams), nhs))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
