#!/usr/bin/env python3
"""Converts x509-limbo's limbo.json into the x509 library's trimmed case file.

Usage: limbo.py LIMBO_JSON OUT   (OUT is libraries/security/x509/tests/limbo/limbo.txt)

x509-limbo (https://github.com/C2SP/x509-limbo) is a suite of path-validation cases. The
file is 42 MB, almost all of it the 9,572 BetterTLS name-constraint cases; this keeps every
other case and one BetterTLS case in BETTERTLS_STRIDE, with certificates as base64 DER and
without descriptions or keys. Cases outside the x509 profile are kept as their id, expected
result and a `skip` reason (no certificates), so the test can list them.

Format: one case per paragraph of `key = value` lines; `trusted` and `untrusted` repeat.
"""
import base64
import calendar
import datetime
import json
import sys

BETTERTLS_STRIDE = 32

# Cases this profile decides differently from the case's expectation, with the decision.
# (x509-limbo marks some pairs as conflicting: each side is one profile's answer.)
PROFILE = {
    'rfc5280::nc::permitted-dns-match-noncritical':
        'profile: a non-critical nameConstraints is applied, not refused (webpki side of a '
        'limbo conflict; decided by Claude)',
    'webpki::eku::ee-without-eku':
        'profile: a leaf without extKeyUsage is accepted (RFC 5280 side of a limbo '
        'conflict; decided by Claude)',
    'webpki::ca-as-leaf':
        'profile: a CA certificate is accepted as the leaf (RFC 5280 side of a limbo '
        'conflict; decided by Claude)',
    'webpki::ee-basicconstraints-ca':
        'profile: a CA certificate is accepted as the leaf (RFC 5280; the CABF rule is '
        'for issuers; decided by Claude)',
    'webpki::eku::ee-anyeku':
        'profile: anyExtendedKeyUsage beside the purpose is accepted (CABF forbids it; '
        'decided by Claude)',
    'webpki::eku::ee-critical-eku':
        'profile: a critical extKeyUsage is accepted (RFC 5280 allows it; decided by '
        'Claude)',
    'webpki::eku::root-has-eku':
        'profile: an anchor with extKeyUsage naming the purpose is accepted (EKU '
        'chaining; decided by Claude)',
    'webpki::aki::root-with-aki-all-fields':
        'profile: authorityCertIssuer and serial in authorityKeyIdentifier are accepted '
        '(RFC 5280 allows them; decided by Claude)',
    'webpki::aki::root-with-aki-ski-mismatch':
        'profile: a self-signed anchor\'s key identifiers are not compared (they are '
        'hints; decided by Claude)',
    'webpki::san::san-critical-with-nonempty-subject':
        'profile: a critical subjectAltName with a subject is accepted (RFC 5280 SHOULD '
        'NOT; decided by Claude)',
    'rfc5280::aki::cross-signed-root-missing-aki':
        'profile: an anchor is trusted as configured; its own authorityKeyIdentifier is '
        'not required (cve::cve-2024-0567 expects such an anchor to work; decided by '
        'Claude)',
    'webpki::san::public-suffix-multi-label-wildcard-san':
        'profile: no public suffix list, so "*.co.uk"-style wildcards are not refused '
        '(decided by Claude)',
}

# The webpki::cn cases check that the subject's common name repeats a subjectAltName
# (CABF 7.1.4.3): this profile never reads the common name.
CN_SKIP = ('profile: the subject common name is not read, so its consistency with '
           'subjectAltName (CABF 7.1.4.3) is not checked (decided by Claude)')

FEATURE_SKIPS = {
    'has-crl': 'revocation (CRLs) is not in scope',
    'has-mldsa': 'ML-DSA is not in the algorithm set (decision 0045)',
    'has-policy-constraints': 'certificate policies are not processed',
}


def der_b64(pem):
    lines = [l for l in pem.strip().splitlines() if not l.startswith('-----')]
    der = base64.b64decode(''.join(lines))
    return base64.b64encode(der).decode()


def skip_reason(t):
    if t['id'] in PROFILE:
        return PROFILE[t['id']]
    if t['id'].startswith('webpki::cn::'):
        return CN_SKIP
    for f in t.get('features') or []:
        if f in FEATURE_SKIPS:
            return FEATURE_SKIPS[f]
    if t.get('crls'):
        return FEATURE_SKIPS['has-crl']
    if t['validation_kind'] != 'SERVER':
        return 'client validation with email identities is not in scope'
    name = t.get('expected_peer_name') or {}
    if name and name.get('kind') not in ('DNS', 'IP'):
        return 'only DNS and IP reference identities'
    return None


def main():
    data = json.load(open(sys.argv[1]))
    out = []
    bettertls = 0
    for t in data['testcases']:
        if t['id'].startswith('bettertls::'):
            bettertls += 1
            if (bettertls - 1) % BETTERTLS_STRIDE != 0:
                continue
        lines = ['id = ' + t['id'], 'expected = ' + t['expected_result']]
        reason = skip_reason(t)
        if reason:
            lines.append('skip = ' + reason)
        else:
            vt = t.get('validation_time')
            if vt:
                when = datetime.datetime.fromisoformat(vt.replace('Z', '+00:00'))
                lines.append('time = %d' % calendar.timegm(when.utctimetuple()))
            name = t.get('expected_peer_name')
            if name:
                lines.append('peer_name = %s:%s' % (name['kind'].lower(), name['value']))
            if t.get('key_usage'):
                lines.append('key_usage = ' + ','.join(t['key_usage']))
            if t.get('max_chain_depth') is not None:
                lines.append('max_depth = %d' % t['max_chain_depth'])
            for c in t['trusted_certs']:
                lines.append('trusted = ' + der_b64(c))
            for c in t['untrusted_intermediates']:
                lines.append('untrusted = ' + der_b64(c))
            lines.append('peer = ' + der_b64(t['peer_certificate']))
        out.append('\n'.join(lines))
    with open(sys.argv[2], 'w') as f:
        f.write('# x509-limbo cases, converted by tools/x509-certs/limbo.py; see that script.\n')
        f.write('# limbo version %s\n\n' % data.get('version'))
        f.write('\n\n'.join(out) + '\n')


if __name__ == '__main__':
    main()
