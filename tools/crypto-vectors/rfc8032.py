#!/usr/bin/env python3
"""Extracts RFC 8032 section 7.1's Ed25519 test vectors (TEST 1, 2, 3, 1024 and
SHA(abc)) from the RFC's text into the CAVP response layout the crypto tests read:
SECRET, PUBLIC, MESSAGE and SIGNATURE per case. Page headers and footers inside the
long message are skipped (only lines of hex digits are taken).

    tools/crypto-vectors/rfc8032.py rfc8032.txt OUT.rsp

Run with `python3 -I`: it reads downloaded data.
"""
import re
import sys

LABELS = {'SECRET KEY:': 'SECRET', 'PUBLIC KEY:': 'PUBLIC', 'MESSAGE': 'MESSAGE',
          'SIGNATURE:': 'SIGNATURE'}


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 2
    text = open(argv[1]).read().splitlines()
    start = next(i for i, ln in enumerate(text) if ln.strip() == '-----TEST 1')
    end = next(i for i, ln in enumerate(text) if i > start and '7.2.  Test Vectors for Ed25519ctx' in ln)
    cases, cur, field = [], None, None
    for ln in text[start:end]:
        s = ln.strip()
        if s.startswith('-----TEST'):
            cur = {'NAME': s[len('-----TEST '):]}
            cases.append(cur)
            field = None
            continue
        label = next((v for k, v in LABELS.items() if s.startswith(k)), None)
        if label:
            field = label
            cur[field] = ''
            continue
        if field and re.fullmatch(r'[0-9a-f]+', s):
            cur[field] += s
        elif s.startswith('ALGORITHM'):
            field = None
    lines = ['# RFC 8032 7.1 Ed25519 test vectors; extracted by tools/crypto-vectors/rfc8032.py.']
    for c in cases:
        lines.append('')
        for k in ('NAME', 'SECRET', 'PUBLIC', 'MESSAGE', 'SIGNATURE'):
            lines.append('%s = %s' % (k, c.get(k, '')))
    open(argv[2], 'w').write('\n'.join(lines) + '\n')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
