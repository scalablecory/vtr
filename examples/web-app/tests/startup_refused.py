#!/usr/bin/env python3
"""The Linux TLS builds refuse bad startup options before they open anything (review M4RR-5).

    startup_refused.py BINARY...

Each BINARY (web_app_linux_tls, web_app_tap_tls) is started with the test credentials
(test_credentials.hpp's chain and key, written to files) and, case by case, a key that is
not the leaf's, a malformed key file (PEM, a 0x prefix, too short), a chain that is not
DER, and port options that are not ports (--https-port, --port: letters, 0, over 65535).
Each must exit with status 2 and its message. The control, the right files and an interface
that does not exist, must get past the credentials and fail on the interface instead
(status 1).
"""
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


def array(text, name):
    m = re.search(r'std::uint8_t %s\[\] = \{([^}]*)\}' % name, text)
    return bytes(int(x, 16) for x in re.findall(r'0x([0-9a-f]{2})', m.group(1)))


def main():
    binaries = sys.argv[1:]
    if not binaries:
        print(__doc__)
        return 2
    creds = open(os.path.join(HERE, '..', 'test_credentials.hpp')).read()
    chain = array(creds, 'leaf') + array(creds, 'intermediate')
    key = array(creds, 'key')
    with tempfile.TemporaryDirectory() as work:
        def write(name, data):
            p = os.path.join(work, name)
            with open(p, 'wb' if isinstance(data, bytes) else 'w') as f:
                f.write(data)
            return p
        good_chain = write('chain.der', chain)
        good_key = write('key.hex', key.hex() + '\n')
        other_key = write('other.hex', '00' * 31 + '01\n')  # a valid scalar, not the leaf's
        pem_key = write('key.pem', '-----BEGIN EC PRIVATE KEY-----\n%s\n'
                        '-----END EC PRIVATE KEY-----\n' % key.hex())
        prefixed_key = write('prefixed.hex', '0x' + key.hex() + '\n')
        short_key = write('short.hex', key.hex()[:-2] + '\n')
        bad_chain = write('chain.pem', '-----BEGIN CERTIFICATE-----\n')
        tls = ['--tls-chain', good_chain, '--tls-key', good_key]
        nowhere = ['--interface', 'vtr-no-such-if0']
        cases = [
            ('a key that is not the leaf\'s', nowhere + ['--tls-chain', good_chain, '--tls-key',
                                                       other_key], 2, 'is not the key of'),
            ('a PEM key file', nowhere + ['--tls-chain', good_chain, '--tls-key', pem_key], 2,
             'not a P-256 private key'),
            ('a 0x-prefixed key', nowhere + ['--tls-chain', good_chain, '--tls-key',
                                             prefixed_key], 2, 'not a P-256 private key'),
            ('a short key', nowhere + ['--tls-chain', good_chain, '--tls-key', short_key], 2,
             'not a P-256 private key'),
            ('a missing key file', nowhere + ['--tls-chain', good_chain, '--tls-key',
                                              os.path.join(work, 'none')], 2, 'cannot read'),
            ('a PEM chain', nowhere + ['--tls-chain', bad_chain, '--tls-key', good_key], 2,
             'not DER certificates'),
            ('no key option', nowhere + ['--tls-chain', good_chain], 2, 'needs --tls-chain'),
            ('--https-port abc', nowhere + tls + ['--https-port', 'abc'], 2, 'not a port number'),
            ('--https-port 70000', nowhere + tls + ['--https-port', '70000'], 2,
             'not a port number'),
            ('--https-port 0', nowhere + tls + ['--https-port', '0'], 2, 'not a port number'),
            ('--https-port 443x', nowhere + tls + ['--https-port', '443x'], 2,
             'not a port number'),
            ('--port -1', nowhere + tls + ['--port', '-1'], 2, 'not a port number'),
            ('--https-port 008443', nowhere + tls + ['--https-port', '008443'], 2,
             'not a port number'),
            ('the control', nowhere + tls + ['--https-port', '8443'], 1, None),
        ]
        failed = 0
        for b in binaries:
            for what, args, want_rc, want_msg in cases:
                try:
                    p = subprocess.run([b] + args, capture_output=True, text=True, timeout=30)
                    rc, err = p.returncode, p.stderr
                except subprocess.TimeoutExpired:
                    rc, err = None, '(still running after 30 s)'
                ok = rc == want_rc and (want_msg in err if want_msg else
                                        'not a P-256' not in err and 'not a port' not in err
                                        and 'is not the key' not in err)
                print('[%s] %s, %s: status %s, %s' % ('ok' if ok else 'FAIL', os.path.basename(b),
                                                      what, rc, err.strip().splitlines()[-1:]))
                failed += not ok
        print('startup_refused: %d of %d cases failed' % (failed, len(cases) * len(binaries)))
        return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
