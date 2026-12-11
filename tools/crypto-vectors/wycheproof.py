#!/usr/bin/env python3
"""Converts a Wycheproof test-vector file (JSON, https://github.com/C2SP/wycheproof,
Apache-2.0 test data) into the CAVP response-file layout the crypto tests read
(libraries/security/crypto/tests/vectors.hpp): `[name = value]` lines carry the group's
parameters, and each test is a block of `name = value` lines separated by blank lines.
Lists (flags) are joined with commas; nested objects (a group's public key) are
flattened as `outer.inner`.

    tools/crypto-vectors/wycheproof.py IN.json OUT.rsp [--drop NAME ...]

`--drop NAME` leaves out a group field (and its nested fields), such as the public key's
DER, PEM and JWK encodings, which the tests do not read. Run with `python3 -I`: it reads
downloaded data.
"""
import json
import sys


def flat(prefix, value, out):
    if isinstance(value, dict):
        for k, v in value.items():
            flat(prefix + '.' + k if prefix else k, v, out)
    elif isinstance(value, list):
        out.append((prefix, ','.join(str(x) for x in value)))
    else:
        out.append((prefix, str(value)))


def main(argv):
    drop = {'tests', 'source'}
    while len(argv) > 3 and argv[-2] == '--drop':
        drop.add(argv[-1])
        argv = argv[:-2]
    if len(argv) != 3:
        print(__doc__)
        return 2
    with open(argv[1]) as f:
        data = json.load(f)
    lines = ['# Wycheproof %s (%s), %d tests; converted by tools/crypto-vectors/wycheproof.py.'
             % (data['algorithm'], argv[1].rsplit('/', 1)[-1], data['numberOfTests'])]
    for g in data['testGroups']:
        lines.append('')
        params = []
        flat('', {k: v for k, v in g.items() if k not in drop}, params)
        for k, v in params:
            lines.append('[%s = %s]' % (k, v))
        for t in g['tests']:
            lines.append('')
            fields = []
            flat('', {k: v for k, v in t.items() if k != 'comment'}, fields)
            for k, v in fields:
                lines.append('%s = %s' % (k, v))
    with open(argv[2], 'w') as f:
        f.write('\n'.join(lines) + '\n')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
