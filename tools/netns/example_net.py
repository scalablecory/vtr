"""The network of an example that has Linux itself at the other end of its wire: a TUN or TAP
device in a network namespace of its own, with no rights needed and nothing outside changed.

A driver of `vtr_example(... DRIVER x.py)`, whose arguments are the example's command, calls
enter(), then add_device(), then start() and show(). Each shows the command line that a reader
would type, so that what the driver prints is what the reader sees. In a line, `./NAME` is the
example. A machine without what is needed ends the driver as a skipped test: the example's
test needs `SKIP_RETURN_CODE 77`.

Users: libraries/net/{dhcp,dhcp6,ethernet,ip,linklocal,mdns,net-config,tcp,
udp}/examples."""
import atexit
import fcntl
import os
import shlex
import shutil
import socket
import struct
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import netns  # noqa: E402
import run_dir  # noqa: E402

SKIPPED = 77
TUNSETIFF, SIOCGIFFLAGS = 0x400454ca, 0x8913
KINDS = {'tun': 0x1001, 'tap': 0x1002}  # with IFF_NO_PI
IFF_RUNNING = 0x40
_devices = []  # add_device's names
_jobs = {}  # what start() gave and end() has not ended: its number in the reader's shell
_sudo = False  # enter's


def skip(why):
    """Ends the driver as a test that cannot run on this machine."""
    print('SKIP:', why, flush=True)
    sys.exit(SKIPPED)


def enter(*programs, sudo=False):
    """Starts this script again in a network of its own. Skips where that, or one of `programs`,
    is missing. With `sudo`, what is shown is typed on the reader's own network, since it needs
    a service that runs there (Avahi): `sudo` stands before what needs root. The script then
    also has mounts of its own, in which it starts that service (netns.Avahi)."""
    global _sudo
    _sudo = sudo
    # check.py sets it for the tests' own scripts. A reader's shell has none, and Python's web
    # server says a line more with it.
    os.environ.pop('PYTHONUNBUFFERED', None)
    if os.environ.get('VTR_IN_NETNS') != '1':
        for program in ('unshare', 'ip') + programs:
            if not shutil.which(program):
                skip('no ' + program)
        if subprocess.run(['unshare', '-Urn', 'true'], stderr=subprocess.DEVNULL).returncode != 0:
            skip('this system gives no network namespace')
    netns.reexec_in_netns(mount=sudo)
    if not sudo:
        print('$ unshare -rn', flush=True)  # as reexec_in_netns did


def prompt(line):
    """The line behind the prompt at which a reader types it."""
    if not _sudo:
        return '# ' + line
    return '$ ' + ('sudo ' if line.startswith(('ip ', './')) else '') + line


def add_device(name, kind, *addresses):
    """Makes the device `name`, of the kind 'tun' or 'tap', with Linux's own `addresses`, each
    with its prefix length."""
    try:
        with open('/dev/net/tun', 'r+b', buffering=0) as probe:
            fcntl.ioctl(probe, TUNSETIFF, struct.pack('16sH22x', b'probe', KINDS[kind]))
    except OSError as e:
        skip('this system gives no %s device (%s)' % (kind.upper(), e.strerror))
    _devices.append(name)
    for line in (['ip tuntap add dev %s mode %s' % (name, kind)] +
                 ['ip address add %s dev %s' % (address, name) for address in addresses] +
                 ['ip link set %s up' % name]):
        if show(line) != 0:
            sys.exit('failed: ' + line)


def command_of(line):
    """The words for a shell to run `line`, in which `./NAME` is the example."""
    example = sys.argv[1:]
    if example:
        line = line.replace('./' + os.path.basename(example[0]), shlex.join(example))
    return ['sh', '-c', line]


def show(line):
    """Shows a command line, runs it, shows what it says, without the blanks that some versions
    of `ip` put at the end of a line, and returns its exit status."""
    print(prompt(line), flush=True)
    p = subprocess.run(command_of(line), stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       timeout=30)
    for said in p.stdout.decode('utf-8', 'replace').splitlines():
        print(said.rstrip(), flush=True)
    return p.returncode


def start(line, ready=True):
    """Shows a command line and leaves it running, until the driver ends. `ready`: it says
    something when it is ready, and that is shown, once Linux sends to the devices."""
    print(prompt(line), '&', flush=True)
    program = subprocess.Popen(command_of('exec ' + line), stdout=subprocess.PIPE)
    atexit.register(_stop, program)
    _jobs[program] = max(_jobs.values(), default=0) + 1
    if ready:
        said = program.stdout.readline().decode()
        if not said:
            sys.exit('ended at once: ' + line)
        for name in _devices:
            wait_until(lambda name=name: _flags(name) & IFF_RUNNING, name + ' does not run')
        print(said, end='', flush=True)
    return program


def start_dnsmasq(options, port=67):
    """Starts a DHCP and name server that knows nothing of this machine's own settings, with its
    messages in server.log, and returns it when it listens at the UDP `port`. It goes with -d,
    which also keeps it from changing its groups: a namespace refuses that. With -5 it does not
    ping an address for three seconds before it offers it."""
    os.chdir(run_dir.make('example'))
    program = start('dnsmasq -d -C /dev/null -hR5 --leasefile-ro %s 2> server.log' % options,
                    ready=False)
    wait_until(lambda: _listens(port) or program.poll() is not None, 'dnsmasq does not listen')
    if program.poll() is not None:
        with open('server.log') as log:
            sys.exit('dnsmasq ended at once: ' + log.read())
    # Who pastes the lines all at once waits by the clock, or loses the program's first question.
    print(prompt('sleep 1'), flush=True)
    return program


def hear(program, but=None):
    """Shows the next line that a program of start() says, and returns it. One that has the text
    `but` is passed over: what the program may say or not, by the moment at which it looked."""
    while True:
        said = program.stdout.readline().decode()
        if not said:
            sys.exit('ended without a word: ' + ' '.join(program.args))
        if but is None or but not in said:
            print(said, end='', flush=True)
            return said


def end(program, status=0):
    """Shows how the reader ends what start() gave, does it, and shows what the program still says.
    A program that does not end with `status` ends the driver; one that does nothing about the
    signal has -15."""
    print(prompt('kill %%%d' % _jobs.pop(program)), flush=True)
    program.terminate()
    print(program.stdout.read().decode(), end='', flush=True)
    if program.wait(15) != status:
        sys.exit('kill does not end it well: ' + ' '.join(program.args))


def side_by_side(*parts):
    """Runs functions of a driver, each of which calls enter(), at the same time, and prints what
    they show one after the other: what each waits for is waited for once. The first that fails
    or skips decides how the driver ends."""
    mine = os.environ.get('VTR_EXAMPLE_PART')
    if mine is not None:
        parts[int(mine)]()
        return
    running = [subprocess.Popen([sys.executable] + sys.argv, stdout=subprocess.PIPE,
                                env=dict(os.environ, VTR_EXAMPLE_PART=str(i)))
               for i in range(len(parts))]
    said = [each.communicate()[0].decode('utf-8', 'replace') for each in running]
    for each, text in zip(running, said):
        print(text, end='', flush=True)
        if each.returncode != 0:
            sys.exit(each.returncode)


def wait_until(holds, otherwise, seconds=10):
    """Waits until `holds()`, and ends the driver with `otherwise` if it does not come."""
    end = time.monotonic() + seconds
    while not holds():
        if time.monotonic() > end:
            sys.exit(otherwise)
        time.sleep(0.01)


def _flags(name):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        packed = fcntl.ioctl(s, SIOCGIFFLAGS, struct.pack('16sH22x', name.encode(), 0))
    return struct.unpack('16sH22x', packed)[1]


def _listens(port):
    """Whether somebody in this network has the UDP port."""
    wanted = ':%04X ' % port
    for table in ('/proc/net/udp', '/proc/net/udp6'):
        with open(table) as sockets:
            if any(wanted in line.split(None, 2)[1] + ' ' for line in sockets):
                return True
    return False


def _stop(program):
    if program.poll() is None:
        program.kill()
    program.wait(5)
