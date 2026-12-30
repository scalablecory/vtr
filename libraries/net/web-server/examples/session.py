"""What the drivers of these examples share: a network of the test's own, in which a server runs
and a person asks it with curl. Each line is shown as it is typed, with what it says."""
import os
import pathlib
import shutil
import signal
import subprocess
import sys
import time

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import netns  # noqa: E402

NAME = os.path.basename(sys.argv[1])


def enter(address=None, card=False):
    """A network with the loopback interface, and one that has `address`. With `card` that one
    passes for a network card, which a program with a name looks for: the system's list of
    interfaces, as this test sees it, says that it has hardware."""
    for program in ('curl', 'openssl'):
        if not shutil.which(program):
            print('SKIP: no ' + program)
            sys.exit(77)
    netns.reexec_in_netns(mount=card)
    if card:
        netns.sh('mount', '-t', 'tmpfs', 'none', '/sys/class/net')
        os.makedirs('/sys/class/net/eth0/device')
    if address:
        netns.setup_dummy(addr=address + '/24')
    else:
        netns.sh('ip', 'link', 'set', 'lo', 'up')


# What a certificate says of itself that signs others.
AUTHORITY = 'basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign\n'


def openssl(*args):
    subprocess.run(['openssl', *args], check=True, capture_output=True, timeout=20)


def make_key(name):
    openssl('genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-out', name)
    os.chmod(name, 0o600)


def sign(name, subject, by, extensions):
    """NAME.pem for NAME.key, signed by BY's key, or by its own."""
    pathlib.Path('extensions').write_text(extensions)
    make_key(name + '.key')
    openssl('req', '-new', '-key', name + '.key', '-subj', '/CN=' + subject, '-out', 'request')
    signer = ['-CA', by + '.pem', '-CAkey', by + '.key'] if by else ['-signkey', name + '.key']
    openssl('x509', '-req', '-in', 'request', '-days', '90', '-extfile', 'extensions', *signer,
            '-set_serial', str(len(name)), '-out', name + '.pem')


def start(*args):
    """The server, once it says that it serves."""
    print(' '.join(['$ ./' + NAME, *args, '&']), flush=True)
    server = subprocess.Popen(sys.argv[1:] + list(args), stdout=subprocess.PIPE, text=True)
    server.typed = ' '.join(['./' + NAME, *args])
    line = 'nothing yet'
    while line and not line.startswith('serving'):
        line = server.stdout.readline()
        print(line, end='', flush=True)
    return server


def type_line(line, found=None):
    """Runs a line of a shell, where ./NAME is the example. `found`: a name under .local, which is
    asked for here and now, as the system of a reader does, whether or not this one is set up to."""
    print('$ ' + line, flush=True)
    command = line.replace('./' + NAME, ' '.join(sys.argv[1:]))
    there = ''
    if found:
        address = netns.resolve(found, time.time() + 10, cross_check=False)
        there = ' --resolve %s.local:8080:%s' % (found, address)
    # Into a pipe curl also writes how far it is, which nobody sees in a terminal.
    quiet = 'curl() { command curl -sS%s "$@"; }; ' % there
    p = subprocess.run(['sh', '-c', quiet + command], stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True, timeout=20)
    if p.stdout:
        print(p.stdout.rstrip(), flush=True)


def wait_for(address, text):
    """Asks until the answer has `text` in it."""
    until = time.monotonic() + 20
    while text not in subprocess.run(['curl', '-s', address], stdout=subprocess.PIPE, text=True,
                                     timeout=20).stdout:
        if time.monotonic() > until:
            sys.exit('it never says ' + text)
        time.sleep(0.02)


def ctrl_c(server):
    """Ends it, and shows what it still says. The shell gives Ctrl-C to a program that it runs
    beside only after `fg`, and names that program then."""
    print('$ fg\n' + server.typed + '\n^C', flush=True)
    server.send_signal(signal.SIGINT)
    print(server.communicate(timeout=20)[0], end='', flush=True)
    if server.returncode != 0:
        sys.exit('it ended with status %d' % server.returncode)
