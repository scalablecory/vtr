#!/usr/bin/env python3
"""Extracts the traces of RFC 8448 (Example Handshake Traces for TLS 1.3) into the
`name = value` block layout the TLS tests read (libraries/security/tls/tests/vectors.hpp):
a `[section = NAME]` line opens each RFC section, and each step of the trace is a block

    step = server derive secret "tls13 c hs traffic"
    PRK = 1dc826e9...
    hash = 860c06ed...

separated by blank lines. Field names are the RFC's ("complete record", "key expanded",
"ClientHello prefix"); values are lowercase hex with no spaces ("(empty)" becomes an
empty value, "0 (all zero octets)" the word `zero`). Steps that say "(same as ...)" and
list no fields are kept, with no fields, so the order is visible.

    tools/crypto-vectors/rfc8448.py rfc8448.txt OUT.txt

Run with `python3 -I`: it reads downloaded data.
"""
import re
import sys

SECTIONS = {'3': 'simple', '4': 'resumed', '5': 'hrr', '6': 'client_auth', '7': 'compat'}
STEP = re.compile(r'^   \{(client|server)\}  (.*)$')
FIELD = re.compile(r'^      (\S.*?)(?: \((\d+) octets\))?:  (.*)$')
HEX = re.compile(r'^\s+((?:[0-9a-f]{2} ?)+)$')
HEADING = re.compile(r'^(\d+)\.  (.*)$')


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 2
    lines = []
    for raw in open(argv[1], encoding='ascii'):
        line = raw.rstrip('\n').rstrip()
        if line.startswith('Thomson ') or line.startswith('RFC 8448 ') or '\f' in line:
            continue
        lines.append(line)

    out = []
    section = None
    step = None       # [who, text, [(name, octets, hex)]]
    field = None
    pending_step = False  # the step's text continues on the next line

    def flush():
        nonlocal step
        if step is None or section is None:
            step = None
            return
        out.append('step = %s %s' % (step[0], step[1].rstrip(':').strip()))
        for name, octets, value in step[2]:
            if octets is not None and len(value) != 2 * octets:
                raise SystemExit('%s/%s: %s has %d hex digits, expected %d' %
                                 (section, step[1], name, len(value), 2 * octets))
            out.append('%s = %s' % (name, value))
        out.append('')
        step = None

    for line in lines:
        h = HEADING.match(line)
        if h:
            flush()
            field = None
            section = SECTIONS.get(h.group(1))
            if section:
                out.append('[section = %s]' % section)
                out.append('')
            continue
        if section is None:
            continue
        s = STEP.match(line)
        if s:
            flush()
            step = [s.group(1), s.group(2), []]
            field = None
            pending_step = not s.group(2).endswith(':') and '(' in s.group(2) and \
                ')' not in s.group(2)
            continue
        if step is None or not line:
            continue
        if pending_step:
            step[1] += ' ' + line.strip()
            pending_step = False
            continue
        f = FIELD.match(line)
        if f:
            name, octets, value = f.group(1), f.group(2), f.group(3).strip()
            if value == '(empty)':
                value = ''
            elif value.startswith('0 (all zero'):
                value = 'zero'
            else:
                value = value.replace(' ', '')
            field = [name, int(octets) if octets else None, value]
            step[2].append(field)
            continue
        m = HEX.match(line)
        if m and field is not None:
            field[2] += m.group(1).replace(' ', '')
            continue
        # Prose between steps (section introductions) ends the step's fields.
        field = None
    flush()
    # Tuples were appended as lists so hex continuation lines could extend them.
    with open(argv[2], 'w', encoding='ascii') as f:
        f.write('# RFC 8448 (Example Handshake Traces for TLS 1.3), extracted by\n')
        f.write('# tools/crypto-vectors/rfc8448.py. Values are hex.\n\n')
        f.write('\n'.join(out))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
