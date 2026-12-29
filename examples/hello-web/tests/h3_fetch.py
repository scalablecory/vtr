"""HTTP/3 checks the hello-web host tests share (hello_linux_test.py, hello_qemu_test.py):
aioquic's Python found as quic's interop test finds it, h3_client.py run with it, the
Alt-Svc values a host with web::h3 announces (decision 0108 item 17), and curl with HTTP/3
(decision 0222) as a second client."""
import glob
import hashlib
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import h2_altsvc  # noqa: E402
import self_signed_check  # noqa: E402


def python():
    """aioquic's Python: $VTR_AIOQUIC_PYTHON, or ~/.local/opt/aioquic-*/bin/python (as
    libraries/net/quic/tests/interop_test.py looks: change both), or None."""
    candidates = [os.environ.get('VTR_AIOQUIC_PYTHON', '')] + sorted(
        glob.glob(os.path.expanduser('~/.local/opt/aioquic-*/bin/python')), reverse=True)
    for c in candidates:
        if c and os.path.exists(c) and subprocess.run(
                [c, '-c', 'import aioquic'], capture_output=True, check=False).returncode == 0:
            return c
    return None


CURL_H3 = os.path.expanduser('~/.local/opt/curl-8.24.0/bin/curl')
STATUS_MARK = '\n--vtr-status '


def curl_h3():
    """curl with HTTP/3 (decision 0222): $VTR_CURL_H3, else CURL_H3, which
    tools/interop/fetch-curl-h3.sh builds, when its features name HTTP3; or None."""
    path = os.environ.get('VTR_CURL_H3') or CURL_H3
    if not os.path.exists(path):
        return None
    version = subprocess.run([path, '--version'], capture_output=True, text=True, check=False)
    return path if re.search(r'^Features:.*\bHTTP3\b', version.stdout, re.M) else None


def curl_answers(stdout, count):
    """The (status, HTTP version, body) of each of `count` transfers whose bodies curl wrote
    to `stdout`, each followed by STATUS_MARK and "STATUS VERSION" (its -w); or None when
    there are not `count` of them."""
    parts = stdout.split(STATUS_MARK)
    if len(parts) != count + 1 or parts[-1].strip() == '':
        return None
    answers = []
    body = parts[0]
    for part in parts[1:]:
        line, _, rest = part.partition('\n')
        words = line.split()
        if len(words) != 2 or not words[0].isdigit():
            return None
        answers.append((int(words[0]), words[1], body))
        body = rest
    return answers


def check_curl(curl, hosts, port, checks, cafile, pin, log, workdir):
    """Why curl over HTTP/3 alone does not serve as it should, or None: from each of
    `hosts`, one curl (--http3-only, pinning `pin`) GETs every path of `checks` (path,
    status, body or None) on one QUIC connection, each answer HTTP/3 with its status and
    body; then curl follows Alt-Svc from HTTPS over TCP to HTTP/3 (--alt-svc, its cache in
    `workdir`)."""
    common = ['-sS', '-g', '--tlsv1.3', '--cacert', cafile, '--pinnedpubkey', pin,
              '--max-time', '20', '-w', STATUS_MARK + '%{http_code} %{http_version}\n']
    for host in hosts:
        name = '[%s]' % host if ':' in host else host
        urls = ['https://%s:%d%s' % (name, port, path) for path, _, _ in checks]
        run = subprocess.run([curl, '-v', '--http3-only'] + common + urls, capture_output=True,
                             text=True, timeout=60, check=False)
        answers = curl_answers(run.stdout, len(urls)) if run.returncode == 0 else None
        if answers is None:
            return 'curl --http3-only from %s: exit %d, %r' % (host, run.returncode,
                                                              (run.stderr or run.stdout)[-400:])
        for (path, status, body), (got, version, text) in zip(checks, answers):
            if version != '3' or got != status or (body is not None and text != body):
                return 'curl --http3-only GET %s from %s: HTTP/%s %d %r, wanted %d %r' % (
                    path, host, version, got, text[:200], status, body)
        # curl 8.24's verbose line for a new connection ("Connected to" in older ones).
        connections = len(re.findall(r'^\* (?:Established connection|Connected) to ',
                                     run.stderr, re.M))
        if connections != 1:
            return 'curl --http3-only from %s opened %d connections, wanted 1' % (host,
                                                                               connections)
        log('curl %s: %d pages over HTTP/3 from %s on one connection, pinned'
            % (curl_version(curl), len(urls), host))
    cache = os.path.join(workdir, 'alt-svc.txt')
    url = 'https://%s:%d/' % ('[%s]' % hosts[0] if ':' in hosts[0] else hosts[0], port)
    versions = []
    for _ in range(2):
        run = subprocess.run([curl, '--alt-svc', cache] + common + [url], capture_output=True,
                             text=True, timeout=60, check=False)
        answers = curl_answers(run.stdout, 1) if run.returncode == 0 else None
        if answers is None:
            return 'curl --alt-svc: exit %d, %r' % (run.returncode, run.stderr[-400:])
        versions.append(answers[0][1])
        self_signed_check.h2_runs += answers[0][1] == '2'
    if versions[0] == '3' or versions[1] != '3':
        return 'curl --alt-svc used HTTP/%s, then HTTP/%s; wanted TCP, then 3' % tuple(versions)
    log('curl followed Alt-Svc from HTTP/%s to HTTP/3' % versions[0])
    return None


def curl_version(curl):
    """curl's version word ("8.24.0")."""
    out = subprocess.run([curl, '--version'], capture_output=True, text=True, check=False)
    return out.stdout.split()[1] if out.stdout.split()[1:] else '?'


def fetch(interpreter, host, port, pin, paths, timeout=60):
    """GETs `paths` over HTTP/3 from host:port with h3_client.py: ({path: (status, length,
    sha256)}, None), or (None, why)."""
    args = [interpreter, os.path.join(HERE, 'h3_client.py'), host, str(port)]
    if pin:
        args += ['--pin', pin]
    try:
        done = subprocess.run(args + list(paths), capture_output=True, text=True,
                              timeout=timeout, check=False)
    except subprocess.TimeoutExpired:
        return None, 'h3_client.py took over %d s' % timeout
    if done.returncode != 0:
        return None, 'h3_client.py exit %d: %r %r' % (done.returncode, done.stdout[-400:],
                                                      done.stderr[-400:])
    answers = {}
    alpn = None
    for line in done.stdout.splitlines():
        words = line.split()
        if words[:1] == ['alpn']:
            alpn = words[1] if len(words) > 1 else ''
        elif len(words) == 4 and words[0] in paths:
            answers[words[0]] = (int(words[1]), int(words[2]), words[3])
    if alpn != 'h3':
        return None, 'ALPN %r, wanted h3: %r' % (alpn, done.stdout[-400:])
    missing = [p for p in paths if p not in answers]
    if missing:
        return None, 'no answer for %r: %r' % (missing, done.stdout[-400:])
    return answers, None


def follow_alt_svc(interpreter, host, port, cafile, pin, path='/'):
    """A client that follows Alt-Svc from HTTP/2 to HTTP/3 (RFC 7838 2): curl GETs `path`
    over HTTP/2 on TCP `port` pinning `pin`, the response's Alt-Svc names the h3
    alternative's port, and h3_client.py GETs `path` there. ((h2 answer, h3 answer), None)
    with each answer (status, sha256 of the body), or (None, why)."""
    marker = '\n--vtr-status '
    cmd = ['curl', '-sS', '-g', '--http2', '--tlsv1.3', '--cacert', cafile, '--pinnedpubkey',
           pin, '--max-time', '20', '-D', '-', '-w', marker + '%{http_code} %{http_version}',
           'https://%s:%d%s' % ('[%s]' % host if ':' in host else host, port, path)]
    run = self_signed_check.run_curl(cmd)
    if run.returncode != 0 or marker not in run.stdout:
        return None, 'curl --http2: %s' % (run.stderr or run.stdout).strip()
    answer, _, tail = run.stdout.rpartition(marker)
    status, _, version = tail.partition(' ')
    if version.strip() != '2':
        return None, 'curl --http2 got HTTP/%s' % version.strip()
    # A text-mode run reads CR LF as LF.
    head, _, body = answer.replace('\r\n', '\n').partition('\n\n')
    found = re.search(r'^alt-svc: *(.*?)$', head, re.M | re.I)
    if not found:
        return None, 'no Alt-Svc over HTTP/2: %r' % head[-300:]
    alternative = re.search(r'(?:^|, *)h3=":(\d+)"', found.group(1))
    if not alternative:
        return None, 'Alt-Svc %r names no h3 alternative' % found.group(1)
    h3_port = int(alternative.group(1))
    answers, why = fetch(interpreter, host, h3_port, pin, [path])
    if why:
        return None, 'HTTP/3 at the Alt-Svc port %d: %s' % (h3_port, why)
    h2 = (int(status), hashlib.sha256(body.encode()).hexdigest())
    return (h2, (answers[path][0], answers[path][2])), None


def check_host(hosts, port, checks, cafile, pin, announced, log):
    """Why a host with web::h3 does not serve HTTP/3 as it should, or None: from each of
    `hosts`, aioquic GETs CHECKS' paths (path, status, body or None), /metrics and the
    dashboard (`/` for text/html) over HTTP/3 on UDP `port` on one connection, pinning
    `pin`; `announced` (the Alt-Svc values got on the plain port and on TCP `port`) are
    every TLS alternative and h3 alone; HTTP/2 on TCP `port` at each host sends h3 alone in
    one ALTSVC frame on stream 0 for that origin (h2_altsvc.py); and a client follows Alt-Svc
    from HTTP/2 to HTTP/3 to the same answer."""
    interpreter = python()
    if interpreter is None:
        return 'no aioquic Python (VTR_AIOQUIC_PYTHON, or ~/.local/opt/aioquic-*/bin/python)'
    wanted = [(p, s, None if b is None else hashlib.sha256(b.encode()).hexdigest())
              for p, s, b in checks] + [('/metrics', 200, None), ('/|text/html', 200, None)]
    for host in hosts:
        answers, why = fetch(interpreter, host, port, pin, [p for p, _, _ in wanted])
        if why:
            return 'HTTP/3 on %s: %s' % (host, why)
        for path, status, digest in wanted:
            got_status, _, got_digest = answers[path]
            if got_status != status or (digest is not None and got_digest != digest):
                return 'HTTP/3 GET %s on %s: %r, wanted %d' % (path, host, answers[path], status)
        if answers['/|text/html'][1] < 1000:
            return 'HTTP/3 on %s: the dashboard is %d octets' % (host, answers['/|text/html'][1])
        log('HTTP/3 on %s: %d pages on one connection, the dashboard and /metrics among them'
            % (host, len(wanted)))
    plain, secure = announced
    if plain != alt_svc_plain(port):
        return 'Alt-Svc on the plain port: %r, wanted %r' % (plain, alt_svc_plain(port))
    if secure != alt_svc_tls(port):
        return 'Alt-Svc on TCP %d: %r, wanted %r' % (port, secure, alt_svc_tls(port))
    log('Alt-Svc %r on the plain port and %r on TCP %d' % (plain, secure, port))
    for host in hosts:
        try:
            why = h2_altsvc.check(host, port, alt_svc_tls(port))
        except (OSError, RuntimeError) as e:
            why = str(e)
        if why:
            return 'HTTP/2 on %s: %s' % (host, why)
        log('HTTP/2 on %s: one ALTSVC frame on stream 0 for %s' % (
            host, h2_altsvc.origin_of(host, port)))
    followed, why = follow_alt_svc(interpreter, hosts[0], port, cafile, pin)
    if why:
        return 'following Alt-Svc from HTTP/2: ' + why
    if followed[0] != followed[1]:
        return 'following Alt-Svc: HTTP/2 answered %r, HTTP/3 %r' % followed
    log('a client followed Alt-Svc from HTTP/2 to HTTP/3 (GET / %d, the same body)' %
        followed[1][0])
    return None


def alt_svc_plain(port, h2=True):
    """The Alt-Svc value on the plain port: every TLS alternative at the HTTPS `port`."""
    value = 'h3=":%d"; ma=86400' % port
    return value + (', h2=":%d"; ma=86400' % port if h2 else '')


def alt_svc_tls(port):
    """The Alt-Svc value on TCP at the HTTPS `port`: HTTP/3 alone."""
    return 'h3=":%d"; ma=86400' % port
