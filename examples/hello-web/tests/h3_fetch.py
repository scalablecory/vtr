"""HTTP/3 checks the hello-web host tests share (hello_linux_test.py, hello_qemu_test.py):
aioquic's Python found as quic's interop test finds it, h3_client.py run with it, and the
Alt-Svc values a host with web::h3 announces (decision 0108 item 17)."""
import glob
import os
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))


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


def alt_svc_plain(port, h2=True):
    """The Alt-Svc value on the plain port: every TLS alternative at the HTTPS `port`."""
    value = 'h3=":%d"; ma=86400' % port
    return value + (', h2=":%d"; ma=86400' % port if h2 else '')


def alt_svc_tls(port):
    """The Alt-Svc value on TCP at the HTTPS `port`: HTTP/3 alone."""
    return 'h3=":%d"; ma=86400' % port
