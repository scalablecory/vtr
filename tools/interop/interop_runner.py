#!/usr/bin/env python3
"""One QUIC interop runner case (decision 0221) with vtr's server against a peer's client:
the runner at its pinned commit, the simulator and the peer's image at their pinned digests
(tools/interop/fetch-interop-runner.sh installs all three), and an image of quic_hq over
the runner's endpoint base (tools/interop/qns/), built here from the binary given, with
hello_web_qns beside it when given (hello-web's HTTP/3 path, which the http3 case needs).

The runner's files stay as fetched: this adds tools/interop/qns/vtr-seccomp.yml through
COMPOSE_FILE, which gives the server service alone Docker's default seccomp profile plus
io_uring (vtr-seccomp.json), and calls the runner's InteropRunner with an implementation
table naming vtr beside the peer.

A case passes when the runner says "succeeded", or when it gives what FINDINGS lists for
the case (each an open finding of phase 11; one that then succeeds is reported, so the
list is kept true). Without the runner, its images or a usable Docker, exit 77 (a skip,
never a pass); an image whose digest is not the pin's, exit 1. $VTR_INTEROP_LOGS names a
directory to keep the runner's logs and captures in (CASE-PEER/), for a failure's reading.

--sweep runs every case of runner_cases.txt against both peers, one after another, and ends
with each one's seconds and the total (all of them are over ten minutes: 0221). It refuses
to start while containers or networks of an old run exist: they would fail its cases.

usage: interop_runner.py CASE PEER QUIC_HQ [HELLO_WEB_QNS]
       interop_runner.py --sweep QUIC_HQ [HELLO_WEB_QNS]"""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
QNS = os.path.join(HERE, 'qns')
RUNNER = os.path.expanduser('~/.local/opt/quic-interop-runner-1458e18')
SKIP = 77
# A case's limit, under its ctest's TIMEOUT so the containers are removed first.
CASE_SECONDS = 55

# Mirrored in tools/interop/fetch-interop-runner.sh: change both.
IMAGES = {
    'sim': 'martenseemann/quic-network-simulator@sha256:'
           '9ad1d3a2eb9e02957c6750fd92dc27378622f8a04c2c982d876d169ebbdfa2e1',
    'base': 'martenseemann/quic-network-simulator-endpoint@sha256:'
            '78d81987a522d543e0781f89c46954a6427588f891b52456f744391ac2b9909b',
    'quic-go': 'martenseemann/quic-go-interop@sha256:'
               '4dce3753b48965072ab837c9b9056d046810618f5687874cdd684e10f7eb2452',
    'ngtcp2': 'ghcr.io/ngtcp2/ngtcp2-interop@sha256:'
              '734bc5067b877033e300d091d0b42d093226558ef4354d0cfccd17fa49fb84bf',
}
PEERS = ('quic-go', 'ngtcp2')

# What the image is built from beside the servers' binaries.
IMAGE_FILES = ('Dockerfile', 'run_endpoint.sh', 'runner_cases.txt')


def read_cases(text):
    """runner_cases.txt's `case` lines: {case: whose ctest tests run it}, in its order.
    Raises ValueError on a line of another form, or a case listed twice."""
    cases = {}
    for line in text.splitlines():
        if not line.startswith('case'):
            continue
        words = line.split(' ')
        if len(words) != 3 or words[0] != 'case' or words[2] not in ('quic', 'hello-web',
                                                                     'none'):
            raise ValueError('not `case NAME quic|hello-web|none`: %r' % line)
        if words[1] in cases:
            raise ValueError('listed twice: %r' % line)
        cases[words[1]] = words[2]
    return cases


with open(os.path.join(QNS, 'runner_cases.txt'), encoding='utf-8') as case_list:
    CASES = read_cases(case_list.read())
# The cases served by hello_web_qns, which must then be given.
NEEDS_HELLO_WEB_QNS = tuple(c for c, tests in CASES.items() if tests == 'hello-web')

# (case, peer) -> (the runner's verdict, why): each an open finding of phase 11, under the
# interop runner's sub-item there.
_NO_ZERO_RTT = 'quic has no 0-RTT (RFC 9001 4.6): run_endpoint.sh refuses the case'
_NO_V2 = 'quic has QUIC version 1 only, not version 2 (RFC 9369): refused'
_NO_PREFERRED = ('the server offers no preferred_address (RFC 9000 9.6), which the case '
                 'needs: refused')
_REBIND = ('after a NAT rebinding the runner does not find a PATH_RESPONSE for each '
           'PATH_CHALLENGE in the client capture (quic-go: nor a PATH_CHALLENGE in the '
           'first server packet on the new path); the peer logs show the response')
FINDINGS = {
    ('zerortt', 'quic-go'): ('unsupported', _NO_ZERO_RTT),
    ('zerortt', 'ngtcp2'): ('unsupported', _NO_ZERO_RTT),
    ('v2', 'quic-go'): ('unsupported', _NO_V2),
    ('v2', 'ngtcp2'): ('unsupported', _NO_V2),
    ('connectionmigration', 'quic-go'): ('unsupported', _NO_PREFERRED),
    ('connectionmigration', 'ngtcp2'): ('unsupported', _NO_PREFERRED),
    ('ecn', 'quic-go'): ('unsupported', 'quic sends no ECN codepoints (RFC 9000 13.4)'),
    ('ecn', 'ngtcp2'): ('failed', 'quic sends no ECN codepoints (RFC 9000 13.4)'),
    ('rebind-port', 'quic-go'): ('failed', _REBIND),
    ('rebind-port', 'ngtcp2'): ('failed', _REBIND),
    ('rebind-addr', 'quic-go'): ('failed', _REBIND),
    ('rebind-addr', 'ngtcp2'): ('failed', _REBIND),
}

VERDICTS = ('succeeded', 'failed', 'unsupported')

DRIVE = r'''
import json, sys
sys.path.insert(0, '.')
from interop import InteropRunner
from testcases_quic import TESTCASES_QUIC
impls, case, peer, output, logs = json.loads(sys.argv[1]), *sys.argv[2:6]
tests = [t for t in TESTCASES_QUIC if t.name() == case]
runner = InteropRunner(implementations=impls, client_server_pairs=[(peer, 'vtr')], tests=tests,
                       measurements=[], output=output, markdown=False, debug=False,
                       log_dir=logs)
runner.run()
'''


def verdict_of(text, case):
    """The runner's verdict on `case` in its JSON output `text`: 'succeeded', 'failed' or
    'unsupported'. Raises ValueError when the output has no such case, or another verdict
    (the runner stopped early, or its format changed)."""
    out = json.loads(text)
    results = out.get('results')
    if not isinstance(results, list) or len(results) != 1:
        raise ValueError('wanted the results of one pair, got %r' % (results,))
    found = [r for r in results[0] if r.get('name') == case]
    if len(found) != 1:
        raise ValueError('no result for %s in %r' % (case, results[0]))
    verdict = found[0].get('result')
    if verdict not in VERDICTS:
        raise ValueError('%s: verdict %r' % (case, verdict))
    return verdict


def judge(case, peer, verdict, findings=None):
    """Why `verdict` on (case, peer) is not what this tree expects, or None."""
    findings = FINDINGS if findings is None else findings
    want = findings.get((case, peer), ('succeeded', None))[0]
    if verdict == want:
        return None
    if want != 'succeeded' and verdict == 'succeeded':
        return '%s against %s now succeeds: remove it from FINDINGS and the plan' % (case,
                                                                                     peer)
    return '%s against %s: %s, wanted %s' % (case, peer, verdict, want)


def pinned_images(inspect=None):
    """None when every pinned image is present at its digest (tagged as the runner names
    it); 'absent: ...' when one is missing; 'wrong: ...' when one has another digest."""
    def default_inspect(name):
        r = subprocess.run(['docker', 'image', 'inspect', name, '--format',
                            '{{json .RepoDigests}}'], capture_output=True, text=True,
                           check=False)
        return json.loads(r.stdout) if r.returncode == 0 else None
    inspect = inspect or default_inspect
    for pinned in IMAGES.values():
        name = pinned.split('@')[0] + ':latest'
        digests = inspect(name)
        if digests is None:
            return 'absent: %s' % name
        if pinned not in digests:
            return 'wrong: %s is %r, not %s' % (name, digests, pinned)
    return None


def build_image(quic_hq, hello_web_qns=None):
    """The vtr endpoint's image from `quic_hq` and, when given, `hello_web_qns` (tagged by
    the binaries' and the scripts' digest, so an unchanged build is not rebuilt): its
    name."""
    servers = {'quic_hq': quic_hq}
    if hello_web_qns:
        servers['hello_web_qns'] = hello_web_qns
    digest = hashlib.sha256()
    for path in (*servers.values(), *(os.path.join(QNS, name) for name in IMAGE_FILES)):
        with open(path, 'rb') as f:
            digest.update(f.read())
    tag = 'vtr-qns:' + digest.hexdigest()[:16]
    with tempfile.TemporaryDirectory() as ctx:
        os.mkdir(os.path.join(ctx, 'bin'))
        for name, path in servers.items():
            shutil.copy(path, os.path.join(ctx, 'bin', name))
        for name in IMAGE_FILES:
            shutil.copy(os.path.join(QNS, name), ctx)
        subprocess.run(['docker', 'build', '-q', '--build-arg', 'BASE=' + IMAGES['base'],
                        '-t', tag, ctx], check=True, capture_output=True)
    return tag


# The runner's containers have these names, whatever directory it runs in (its
# docker-compose.yml), so another copy's stand in the way too.
CONTAINERS = ('sim', 'server', 'client')
# Compose names a project, and so its networks, for the runner's directory: this and the
# commit.
PROJECT = 'quic-interop-runner'


def docker_names(kind):
    """The (name, compose project) of every container ('ps', stopped ones too) or network
    ('network'). Raises RuntimeError when docker cannot say."""
    listing = {'ps': ['ps', '-a', '--format',
                      '{{.Names}}\t{{.Label "com.docker.compose.project"}}'],
               'network': ['network', 'ls', '--format',
                           '{{.Name}}\t{{.Label "com.docker.compose.project"}}']}[kind]
    r = subprocess.run(['docker'] + listing, capture_output=True, text=True, check=False)
    if r.returncode != 0:
        raise RuntimeError('docker %s failed: %s' % (' '.join(listing[:2]), r.stderr.strip()))
    return [tuple(line.partition('\t')[::2]) for line in r.stdout.splitlines()]


def leftovers(names=docker_names):
    """The runner's containers and networks that exist, as 'container NAME' or 'network
    NAME': a run beside them would fail on their names or overlap their addresses."""
    found = ['container ' + name for name, project in names('ps')
             if name in CONTAINERS or project.startswith(PROJECT)]
    return found + ['network ' + name for name, project in names('network')
                    if project.startswith(PROJECT)]


def sweep(run_one, with_hello_web_qns, clock=time.monotonic):
    """--sweep: `run_one(case, peer)` -> (exit status, outcome) for every case and peer,
    then each one's seconds and the total: 0, or 1 when one failed. A case no ctest runs is
    listed but fails nothing: it is there for its time. Without hello_web_qns its cases are
    named as not run."""
    rows, failed = [], 0
    began = clock()
    for case, tests in CASES.items():
        if case in NEEDS_HELLO_WEB_QNS and not with_hello_web_qns:
            print('not run: %s (it needs HELLO_WEB_QNS)' % case)
            continue
        for peer in PEERS:
            case_began = clock()
            status, outcome = run_one(case, peer)
            rows.append((case, peer, outcome, clock() - case_began,
                         '' if tests != 'none' else '  (no ctest)'))
            if status != 0 and tests != 'none':
                failed += 1
    print('interop runner sweep:')
    for row in rows:
        print('  %-20s %-8s %-12s %6.1f s%s' % row)
    print('interop runner sweep: %d runs, %d failed, %.1f s in all' % (len(rows), failed,
                                                                      clock() - began))
    return 1 if failed else 0


def usage():
    print(__doc__[__doc__.index('usage:'):], file=sys.stderr)
    return 2


def main(argv):
    if argv[1:2] == ['--sweep']:
        if len(argv) not in (3, 4):
            return usage()
        case, peer, servers = None, None, argv[2:]
    elif len(argv) not in (4, 5) or argv[1] not in CASES or argv[2] not in PEERS or (
            argv[1] in NEEDS_HELLO_WEB_QNS and len(argv) != 5):
        return usage()
    else:
        case, peer, servers = argv[1], argv[2], argv[3:]
    if not os.path.exists(os.path.join(RUNNER, 'interop.py')):
        print('SKIP: the interop runner is not installed (tools/interop/fetch-interop-runner.sh)')
        return SKIP
    if subprocess.run(['docker', 'info'], capture_output=True, check=False).returncode != 0:
        print('SKIP: docker is not usable here')
        return SKIP
    images = pinned_images()
    if images is not None:
        print(('SKIP: image ' if images.startswith('absent') else 'FAIL image ') + images)
        return SKIP if images.startswith('absent') else 1
    if case is None:
        try:
            old = leftovers()
        except RuntimeError as e:
            print('FAIL %s: cannot tell whether an old run is in the way' % e)
            return 1
        if old:
            print('FAIL an old run is in the way, remove it first: ' + ', '.join(old))
            return 1
    image = build_image(*servers)
    if case is None:
        return sweep(lambda c, p: run_case(c, p, image), len(servers) == 2)
    return run_case(case, peer, image)[0]


def run_case(case, peer, image):
    """One case against one peer's client, `image` the server: (exit status, the runner's
    verdict, or 'over time' or 'no verdict')."""
    impls = {'vtr': {'image': image, 'url': 'vtr'},
             peer: {'image': IMAGES[peer].split('@')[0] + ':latest', 'url': peer}}
    env = dict(os.environ,
               COMPOSE_FILE='docker-compose.yml:' + os.path.join(QNS, 'vtr-seccomp.yml'),
               VTR_SECCOMP_PROFILE=os.path.join(RUNNER, 'vtr-seccomp.json'))
    with tempfile.TemporaryDirectory() as work:
        output = os.path.join(work, 'result.json')
        logs = os.path.join(work, 'logs')
        began = time.monotonic()
        try:
            run = subprocess.run([os.path.join(RUNNER, 'venv', 'bin', 'python'), '-c', DRIVE,
                                  json.dumps(impls), case, peer, output, logs],
                                 cwd=RUNNER, env=env, capture_output=True, text=True,
                                 timeout=CASE_SECONDS, check=False)
        except subprocess.TimeoutExpired:
            # The runner's containers outlive it: remove them, or the next case's network
            # overlaps theirs.
            subprocess.run(['docker', 'compose', 'down', '--timeout', '1'], cwd=RUNNER,
                           env=env, capture_output=True, check=False)
            print('FAIL %s against %s took over %d s (a case over a minute is dropped by '
                  'name: decision 0221)' % (case, peer, CASE_SECONDS))
            return 1, 'over time'
        took = time.monotonic() - began
        keep = os.environ.get('VTR_INTEROP_LOGS')
        if keep and os.path.isdir(logs):
            shutil.copytree(logs, os.path.join(keep, '%s-%s' % (case, peer)),
                            dirs_exist_ok=True)
        try:
            with open(output) as f:
                verdict = verdict_of(f.read(), case)
        except (OSError, ValueError) as e:
            print('FAIL the runner gave no verdict (%s); exit %d:\n%s' % (e, run.returncode,
                                                                          run.stderr[-3000:]))
            return 1, 'no verdict'
        print('interop runner: %s, %s client against vtr: %s in %.1f s' % (case, peer, verdict,
                                                                         took))
        problem = judge(case, peer, verdict)
        if problem:
            print('FAIL ' + problem)
            print(run.stderr[-4000:])
            return 1, verdict
        if (case, peer) in FINDINGS:
            print('finding: ' + FINDINGS[(case, peer)][1])
    return 0, verdict


if __name__ == '__main__':
    sys.exit(main(sys.argv))
