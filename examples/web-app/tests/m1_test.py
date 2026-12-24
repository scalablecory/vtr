#!/usr/bin/env python3
"""M1 acceptance test for one composition.

usage: m1_test.py linux-sockets|linux-tap|uefi|kernel <binary or image> [--shipped] [--idle]
                  [--arch x86_64|aarch64] [--nic virtio|e1000e|igb] [--https] [--ca PEM]
                  [--cpu MODEL] [--device DEVICE]... [--vhdx]   (uefi, x86_64)
                  [--machine xlnx-zcu102 --dtb TREE | --board zero2w|3b --dtb TREE]   (kernel)

Starts the composition in an unprivileged network namespace, resolves its name with mDNS (a legacy
unicast query to 224.0.0.251:5353, cross-checked with dig), makes two HTTP requests with curl to the
resolved address, and checks that the uptime advances. For linux-tap and uefi the app gets its
address from dnsmasq over DHCP. For uefi and kernel the NIC's link is then taken down and up through
the QEMU monitor: the image must report both, keep its address (DHCP INIT-REBOOT) and serve again
(uefi: with no second ready line). kernel is the arm64 Image on a QEMU board (xlnx-zcu102: the
Cadence GEM, its PHY polled over MDIO).

--https (M4): the composition is the TLS build, serving HTTP on port 80 and HTTPS on 443
under one connection budget. The Linux builds get a certificate for vtr.local made fresh by
openssl (--tls-chain, --tls-key); the UEFI image has the test credentials compiled in, and
curl trusts tests/test_ca.pem. Beyond the plain checks: two HTTPS GETs with curl (TLS 1.3,
the chain verified for vtr.local) whose uptime advances, 8 HTTP and 8 HTTPS curls at once,
and each port flooded with 30 silent connections while the other port still answers; the
budget's counters in /stats show the flood held no more than its share; DNS-SD advertises
_https._tcp on 443 beside _http._tcp on 80; and 56 peers that complete the handshake on 443
and then stop acknowledging (an nftables rule drops everything the server sends them but
SYN-ACKs) do not keep port 80 from being served (review M4R-1, decision 0064). With
--https the link flap is also followed by an HTTPS GET. --https --shipped: the shipped TLS
build, without /stats on either port (the budget counters are not read); --ca: the root
of the image's credentials when they are not the test ones.
"""
import http.client
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'test-runner'))
import listener_options  # noqa: E402
import netns  # noqa: E402
import qemu_run  # noqa: E402
import tcp_control  # noqa: E402

HOST_ADDR = '192.168.100.1'
NAME = 'vtr'


def fail(msg, logs=()):
    for title, text in logs:
        sys.stderr.write('--- %s ---\n%s\n' % (title, text))
    sys.exit('M1 FAILED: ' + msg)


def get(url):
    r = subprocess.run(['curl', '-sS', '--max-time', '5', url], capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError('curl %s: %s' % (url, r.stderr))
    m = re.search(r'uptime_ms: (\d+)', r.stdout)
    if not m or 'Hello from vtr!' not in r.stdout:
        raise RuntimeError('unexpected response: %r' % r.stdout)
    return int(m.group(1)), r.stdout


def mdns_probes(addr):
    """The responder's probes so far, from /stats (a test image's)."""
    r = subprocess.run(['curl', '-sS', '--max-time', '5', 'http://%s/stats' % addr],
                       capture_output=True, text=True)
    m = re.search(r'^mdns\.probes (\d+)', r.stdout, re.M)
    if r.returncode != 0 or not m:
        raise RuntimeError('no mdns.probes in /stats: %r' % r.stdout[:200])
    return int(m.group(1))


def make_credentials(work):
    """A P-256 CA and a leaf for vtr.local it signed, by openssl; returns the CA's PEM, the
    leaf's DER and a file with the leaf key's scalar in hex (the Linux TLS builds' format)."""
    def run(*args):
        subprocess.run(['openssl', *args], cwd=work, capture_output=True, text=True, check=True)
    with open(os.path.join(work, 'x509.cnf'), 'w') as f:
        f.write('[req]\ndistinguished_name = dn\nprompt = no\n[dn]\nCN = vtr m1 ca\n'
                '[ca]\nbasicConstraints = critical,CA:TRUE\nkeyUsage = critical,keyCertSign\n'
                'subjectKeyIdentifier = hash\n'
                '[leaf]\nbasicConstraints = critical,CA:FALSE\n'
                'keyUsage = critical,digitalSignature\nextendedKeyUsage = serverAuth\n'
                'subjectAltName = DNS:vtr.local\nsubjectKeyIdentifier = hash\n'
                'authorityKeyIdentifier = keyid\n')
    run('req', '-x509', '-config', 'x509.cnf', '-extensions', 'ca', '-newkey', 'ec', '-pkeyopt',
        'ec_paramgen_curve:P-256', '-nodes', '-keyout', 'ca.key', '-out', 'ca.pem', '-days', '2')
    run('genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-out', 'leaf.key')
    run('req', '-new', '-config', 'x509.cnf', '-key', 'leaf.key', '-subj', '/CN=vtr.local',
        '-out', 'leaf.csr')
    run('x509', '-req', '-in', 'leaf.csr', '-CA', 'ca.pem', '-CAkey', 'ca.key', '-CAcreateserial',
        '-days', '1', '-extfile', 'x509.cnf', '-extensions', 'leaf', '-out', 'leaf.pem')
    run('x509', '-in', 'leaf.pem', '-outform', 'der', '-out', 'leaf.der')
    text = subprocess.run(['openssl', 'pkey', '-in', 'leaf.key', '-text', '-noout'], cwd=work,
                          capture_output=True, text=True, check=True).stdout
    m = re.search(r'priv:\s*\n((?:\s+[0-9a-f:]+\n)+)', text)
    raw = bytes.fromhex(re.sub(r'[\s:]', '', m.group(1)))
    with open(os.path.join(work, 'leaf.hex'), 'w') as f:
        f.write((b'\0' * (32 - len(raw)) + raw)[-32:].hex() + '\n')
    return (os.path.join(work, 'ca.pem'), os.path.join(work, 'leaf.der'),
            os.path.join(work, 'leaf.hex'))


def curl_https(addr, ca, path='/'):
    return ['curl', '-sS', '--verbose', '--max-time', '10', '--tlsv1.3', '--cacert', ca,
            '--write-out', '%{stderr}\nTCP local=[%{local_ip}]:%{local_port} '
            'remote=[%{remote_ip}]:%{remote_port} exit=%{exitcode}\n',
            '--resolve', '%s.local:443:%s' % (NAME, addr), 'https://%s.local%s' % (NAME, path)]


def get_https(addr, ca):
    r = subprocess.run(curl_https(addr, ca), capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError('curl https://%s.local/ (%s): %s' % (NAME, addr, r.stderr))
    m = re.search(r'uptime_ms: (\d+)', r.stdout)
    if not m or 'Hello from vtr!' not in r.stdout:
        raise RuntimeError('unexpected HTTPS response: %r' % r.stdout)
    return int(m.group(1)), r.stdout


def check_https_clients(addr, ca):
    """Both ports at once: eight curls each, keeping verbose stderr off response stdout."""
    commands = [['curl', '-sS', '--max-time', '20', 'http://%s/' % addr] for _ in range(8)]
    commands += [curl_https(addr, ca) for _ in range(8)]
    procs = []
    with tempfile.TemporaryDirectory(prefix='vtr-m1-curl-') as directory:
        try:
            for i, command in enumerate(commands):
                # A file cannot block a child when earlier clients are still awaited.
                with open(os.path.join(directory, str(i)), 'w') as diagnostic:
                    procs.append(subprocess.Popen(command, stdout=subprocess.PIPE,
                                                  stderr=diagnostic, text=True))
            for i, p in enumerate(procs):
                out = p.communicate(timeout=30)[0]
                if p.returncode != 0 or 'Hello from vtr!' not in out:
                    with open(os.path.join(directory, str(i)), 'rb') as diagnostic:
                        diagnostic.seek(0, os.SEEK_END)
                        diagnostic.seek(max(0, diagnostic.tell() - 4000))
                        trace = diagnostic.read().decode('utf-8', 'replace')
                    raise RuntimeError('concurrent %s curl %d failed: response %r\n'
                                       '--- client stderr (last 4000 bytes) ---\n%s'
                                       % ('HTTP' if i < 8 else 'HTTPS', i, out[:200], trace))
        finally:
            for p in procs:
                if p.poll() is None:
                    p.kill()
                p.communicate()


def cpu_has_aes():
    """Whether this machine's CPU has the instructions AES-GCM uses (crypto::cpu_features)."""
    with open('/proc/cpuinfo') as f:
        flags = set(re.search(r'^(?:flags|Features)\s*:(.*)$', f.read(), re.M).group(1).split())
    return 'aes' in flags and ('pclmulqdq' in flags or 'pmull' in flags)


def check_https(addr, ca, shipped=False, aes=None):
    """`aes`: whether the server's CPU has AES instructions, where the test can tell."""
    # Two GETs over TLS 1.3, the chain verified for vtr.local; the uptime advances.
    up1, _ = get_https(addr, ca)
    time.sleep(1.0)
    up2, body = get_https(addr, ca)
    if up2 - up1 < 900:
        raise RuntimeError('HTTPS uptime did not advance: %d then %d' % (up1, up2))
    check_https_clients(addr, ca)
    # Neither port starves the other: 30 silent connections on one (more than it may hold),
    # then the other answers.
    for port, other in ((443, 'http'), (80, 'https')):
        socks = [socket.create_connection((addr, port), timeout=5) for _ in range(30)]
        time.sleep(1.0)
        if other == 'http':
            get('http://%s/' % addr)
        else:
            get_https(addr, ca)
        for s in socks:
            s.close()
        time.sleep(0.5)
    if shipped:
        # The shipped TLS build serves no /stats on either port (review M4R-7).
        r = subprocess.run(curl_https(addr, ca, '/stats') + ['-o', '/dev/null', '-w',
                                                            '%{http_code}'],
                           capture_output=True, text=True)
        if r.stdout.strip() != '404':
            raise RuntimeError('shipped TLS build serves /stats over HTTPS: %r' % r.stdout)
        print('https (shipped): uptime %d -> %d ms; no /stats' % (up1, up2))
    else:
        r = subprocess.run(['curl', '-sS', '--max-time', '5', 'http://%s/stats' % addr],
                           capture_output=True, text=True)
        stats = dict(re.findall(r'^(https\.\w+) (\d+)', r.stdout, re.M))
        # Each flood took the 24 connections a listener may hold (32 less the other's
        # reserve of 8), and no more: the rest were refused.
        if (int(stats.get('https.tls_peak', 0)) != 24
                or int(stats.get('https.plain_peak', 0)) != 24
                or int(stats.get('https.tls_refused', 0)) == 0
                or int(stats.get('https.plain_refused', 0)) == 0
                or int(stats.get('https.handshakes', 0)) < 11):
            raise RuntimeError('https counters after the floods: %r' % stats)
        if aes is not None and stats.get('https.aes_instructions') != str(int(aes)):
            raise RuntimeError('TLS uses the CPU\'s AES instructions: %r, and the CPU has them: %r'
                               % (stats.get('https.aes_instructions'), aes))
        print('https: uptime %d -> %d ms; %s' % (up1, up2, ', '.join(
            '%s %s' % kv for kv in sorted(stats.items()))))
    check_https_advertised(addr)
    check_vanishing_peers(addr)
    return body


def dig(addr, name, rtype):
    r = subprocess.run(['dig', '+short', '+time=2', '+tries=2', '-p', '5353', '@' + addr, name,
                        rtype], capture_output=True, text=True)
    return r.stdout.split('\n')[0].strip()


def check_https_advertised(addr):
    # DNS-SD (RFC 6763) advertises _https._tcp on port 443 beside _http._tcp on 80, both on
    # vtr.local (review M4R-8): the PTR names an instance whose SRV has the port.
    for service, port in (('_http._tcp', 80), ('_https._tcp', 443)):
        instance = dig(addr, service + '.local', 'PTR')
        if not instance.endswith(service + '.local.'):
            raise RuntimeError('no PTR for %s.local: %r' % (service, instance))
        srv = dig(addr, instance, 'SRV').split()
        if len(srv) != 4 or srv[2] != str(port) or srv[3] != NAME + '.local.':
            raise RuntimeError('SRV of %s: %r, expected port %d on %s.local'
                               % (instance, srv, port, NAME))
    print('dns-sd: _http._tcp on 80 and _https._tcp on 443')


def check_vanishing_peers(addr):
    # Peers that complete the handshake on 443 and then stop acknowledging (review M4R-1):
    # 56 connections, then everything the server sends them is dropped (an nftables rule in
    # this namespace keeps only SYN-ACKs from port 443), so the connections the server
    # refuses or closes at its handshake deadline wait in FIN-WAIT-1 for an ACK that never
    # comes. They must not keep port 80 from being served: the native stack resets such
    # orphans when its table is full (decision 0064).
    rule = 'tcp sport 443 tcp flags & (syn | ack) != syn | ack drop'
    netns.sh('nft', 'add', 'table', 'inet', 'm4r1')
    netns.sh('nft', 'add', 'chain', 'inet', 'm4r1', 'in',
             '{ type filter hook input priority 0; }')
    netns.sh('nft', 'add', 'rule', 'inet', 'm4r1', 'in', *rule.split())
    socks = []
    try:
        for _ in range(56):
            try:
                socks.append(socket.create_connection((addr, 443), timeout=5))
            except OSError:
                pass
        # Past the handshake deadline (10 s): every one is closed by the server by now.
        time.sleep(12.0)
        for i in range(3):
            get('http://%s/' % addr)
            time.sleep(0.5)
    finally:
        netns.sh('nft', 'delete', 'table', 'inet', 'm4r1')
        for s in socks:
            s.close()
    print('vanishing peers: %d opened on 443, port 80 served after' % len(socks))


def monitor(path, command):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(path)
    s.settimeout(2)
    try:
        s.recv(4096)  # banner
    except socket.timeout:
        pass
    s.sendall((command + '\n').encode())
    time.sleep(0.2)
    s.close()


def count_output(out, text):
    out.seek(0)
    return out.read().count(text)


def wait_output(out, text, deadline, seen=0):
    """Waits until `text` appears more than `seen` times in the output."""
    while time.time() < deadline:
        if count_output(out, text) > seen:
            return True
        time.sleep(0.1)
    return False


def check_frames(native, addr):
    # The frames' source (the default pool) reports in /stats, having served the app's
    # frames: blocks allocated, and some in use while the app runs.
    del native  # every build reports the same group
    r = subprocess.run(['curl', '-sS', '--max-time', '5', 'http://%s/stats' % addr],
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError('/stats failed: %r' % r.stderr[:200])
    for key in ('frames.allocated', 'frames.in_use'):
        m = re.search(r'\n%s (\d+)' % re.escape(key), r.stdout)
        if not m or int(m.group(1)) == 0:
            lines = [l for l in r.stdout.splitlines() if l.startswith('frames.')]
            raise RuntimeError('%s missing or 0: %s' % (key, ', '.join(lines)))


SD_MIB = 4  # the 3B's card: an SDSC card of 8192 blocks, qemu_run.sd_pattern_image's


def sd_digest(path, blocks=8):
    # FNV-1a (32 bits) over the card's first blocks, as examples/web-app/rpi_sd.hpp reads them.
    h = 2166136261
    with open(path, 'rb') as f:
        for b in f.read(blocks * 512):
            h = ((h ^ b) * 16777619) & 0xffffffff
    return h


def check_sd(out, card):
    # The 3B read its card at boot: its size and the digest of its first 8 blocks.
    want = 'sd: %d blocks, the first 8 read at boot, digest %08x\n' % (SD_MIB * 2048,
                                                                       sd_digest(card))
    out.seek(0)
    text = out.read()
    if want not in text:
        lines = [l for l in text.splitlines() if l.startswith('sd:')]
        raise RuntimeError('the SD card was not read at boot (want %r): %s' % (want, lines))


def check_idle(out, phy_polls=False):
    # The image dumps its counters every 30 s. Between two dumps of an idle image (a lease
    # far from renewal, the name announced, no connections) the executor's timers fire only
    # for the dump itself: no task polls (the console milestones, the responder's address
    # and the stack's deadlines are event driven), and the protocols have nothing due.
    # phy_polls (the GEM kernel image): the PHY is polled once a second by a source of the
    # run loop (gem_link.hpp), not a timer: 30 polls between the dumps, no more.
    deadline = time.time() + 80
    fired = []
    while time.time() < deadline and len(fired) < 2:
        out.seek(0)
        fired = [int(v) for v in re.findall(r'^exec\.timers_fired (\d+)$', out.read(), re.M)]
        time.sleep(0.5)
    if len(fired) < 2:
        raise RuntimeError('fewer than two counter dumps: %r' % fired)
    out.seek(0)
    text = out.read()
    waits = [int(v) for v in re.findall(r'^exec\.idle_waits (\d+)$', text, re.M)]
    woke = fired[1] - fired[0]
    print('idle: %d timer wakeups, %d idle waits in 30 s' % (woke, waits[1] - waits[0]))
    if woke > 1:
        raise RuntimeError('idle image took %d timer wakeups in 30 s (expected 1, the dump)'
                           % woke)
    if phy_polls:
        polls = [int(v) for v in re.findall(r'^phy\.polls (\d+)$', text, re.M)]
        n = polls[1] - polls[0]
        print('idle: %d PHY polls in 30 s' % n)
        if not 28 <= n <= 31:
            raise RuntimeError('idle image polled its PHY %d times in 30 s (expected 30)' % n)


def main():
    kind, target = sys.argv[1], os.path.abspath(sys.argv[2])
    # --shipped: the default build, without the test services (discard, chargen, /stats).
    shipped = '--shipped' in sys.argv[3:]
    # --idle (uefi, kernel): no HTTP; the image's timer wakeups between two counter dumps
    # (and on the GEM kernel image, its PHY polls).
    idle = '--idle' in sys.argv[3:]
    # --arch aarch64 (uefi): the AArch64 image on QEMU's virt machine (TCG, AAVMF).
    arch = sys.argv[sys.argv.index('--arch') + 1] if '--arch' in sys.argv[3:] else 'x86_64'
    # --nic e1000e|igb (uefi, x86_64): the image built for that QEMU NIC (decision 0060)
    # instead of virtio-net.
    nic = sys.argv[sys.argv.index('--nic') + 1] if '--nic' in sys.argv[3:] else 'virtio'
    nic_device = {'virtio': 'virtio-net-pci', 'e1000e': 'e1000e', 'igb': 'igb'}[nic]
    # uefi, x86_64: --cpu, QEMU's CPU model (host, with a hypervisor's enlightenments:
    # host,hv-time,...); --device, another device (repeatable); --vhdx, the image on a SCSI
    # disk, as a Generation 2 VM has it (qemu_run.vhdx_of).
    cpu = sys.argv[sys.argv.index('--cpu') + 1] if '--cpu' in sys.argv[3:] else 'host'
    devices = [arg for i, word in enumerate(sys.argv) if word == '--device'
               for arg in ('-device', sys.argv[i + 1])]
    vhdx = '--vhdx' in sys.argv[3:]
    # kernel --board: a Raspberry Pi kernel image on QEMU raspi3b (--dtb its tree), the
    # network QEMU's usb-net on the DWC2 root port (--board zero2w) or behind a usb-hub
    # (--board 3b).
    # usb-net does not model link changes, so there is no link flap. Nor can the function be
    # unplugged instead (device_del): QEMU 11.1.4's DWC2 model then asserts in usb_ep_get on a
    # channel it still retries after a NAK (hcd-dwc2.c, dwc2_work_bh); the recovery is tested
    # against the simulated host and the register model (usb_test, dwc2_test).
    board = sys.argv[sys.argv.index('--board') + 1] if '--board' in sys.argv[3:] else None
    dtb = sys.argv[sys.argv.index('--dtb') + 1] if '--dtb' in sys.argv[3:] else None
    https = '--https' in sys.argv[3:]
    # kernel: an arm64 Image (the aarch64-kernel platform) on --machine (xlnx-zcu102 by
    # default) with the tree --dtb; it has no wall clock and links as a UEFI image does.
    machine = sys.argv[sys.argv.index('--machine') + 1] if '--machine' in sys.argv[3:] \
        else 'xlnx-zcu102'
    # The images without a wall clock: no Date header, platform frame counters in /stats.
    native = kind in ('uefi', 'kernel')
    netns.reexec_in_netns()
    tls_args, ca = [], None
    if https:
        if kind == 'uefi':
            # The image's compiled-in credentials: the test ones, or with --ca the root of
            # the shipped image's (throwaway credentials made by the build).
            ca = (sys.argv[sys.argv.index('--ca') + 1] if '--ca' in sys.argv[3:]
                  else os.path.join(HERE, 'test_ca.pem'))
        else:
            ca, chain, key = make_credentials(tempfile.mkdtemp(prefix='vtr-m1-tls-'))
            tls_args = ['--tls-chain', chain, '--tls-key', key]
    logs = []
    procs = []
    dns = None
    mon = None
    started = time.time()
    capture = None
    try:
        if kind == 'linux-sockets':
            netns.setup_dummy('eth0', HOST_ADDR + '/24')
            if https:
                capture = tcp_control.Capture(443, families=(4,))
            out = qemu_run.output_file()  # read while the app writes: appended to
            app = subprocess.Popen([target, '--interface', 'eth0', '--port', '80',
                                    '--hostname', NAME] + tls_args,
                                   stdout=out, stderr=subprocess.STDOUT)
            procs.append(('app', app, out))
        else:
            netns.setup_tap('tap0', HOST_ADDR + '/24')
            dns = netns.Dnsmasq('tap0')
            out = qemu_run.output_file()
            if kind == 'linux-tap':
                cmd = [target, '--interface', 'tap0', '--port', '80', '--hostname', NAME] + tls_args
            elif kind == 'kernel':
                if board:
                    # A Pi on raspi3b: usb-net, no monitor (so no link flap).
                    net = ['-netdev', 'tap,id=n0,ifname=tap0,script=no,downscript=no']
                    if board == '3b':
                        net += ['-device', 'usb-hub,port=1',
                                '-device', 'usb-net,netdev=n0,mac=02:76:74:72:00:02,port=1.1']
                        # The board's SD card, which the image reads at boot (rpi_sd.hpp).
                        sd_card = os.path.join(tempfile.mkdtemp(prefix='vtr-m1-'), 'sd.img')
                        qemu_run.sd_pattern_image(sd_card, SD_MIB)
                        net += ['-drive', 'if=sd,format=raw,file=' + sd_card]
                    else:
                        net += ['-device', 'usb-net,netdev=n0,mac=02:76:74:72:00:02,port=1']
                    cmd = qemu_run.qemu_command_kernel(target, 'raspi3b', dtb) + net
                else:
                    # The arm64 Image on --machine (TCG), the tree from --dtb (QEMU fills
                    # its rng-seed with random bytes at reset), the tap on the board's
                    # first NIC.
                    tmp = tempfile.mkdtemp(prefix='vtr-m1-')
                    mon = os.path.join(tmp, 'monitor')
                    cmd = qemu_run.qemu_command_kernel(
                        target, machine, dtb,
                        netdev='tap,id=n0,ifname=tap0,script=no,downscript=no',
                        mac='02:76:74:72:00:02') + ['-monitor', 'unix:%s,server,nowait' % mon]
            else:
                tmp = tempfile.mkdtemp(prefix='vtr-m1-')
                vars_ = os.path.join(tmp, 'vars.fd')
                mon = os.path.join(tmp, 'monitor')
                shutil.copy(qemu_run.vars_template(arch), vars_)
                img = os.path.join(tmp, 'esp.img')
                shutil.copy(target, img)
                cmd = qemu_run.qemu_command(
                    img, vars_, netdev='tap,id=n0,ifname=tap0,script=no,downscript=no',
                    mac='02:76:74:72:00:02', arch='aarch64') + [
                    '-monitor', 'unix:%s,server,nowait' % mon]
            if kind == 'uefi' and arch == 'x86_64':
                disk = (qemu_run.boot_disk_args(qemu_run.vhdx_of(target, tmp)) if vhdx
                        else ['-drive', 'format=raw,snapshot=on,file=' + target])
                cmd = [qemu_run.qemu_binary('qemu-system-x86_64'), '-machine', 'q35,accel=kvm',
                       '-cpu', cpu, '-m', '256',
                       '-display', 'none', '-serial', 'stdio', '-no-reboot',
                       '-drive', 'if=pflash,format=raw,readonly=on,'
                       'file=/usr/share/OVMF/OVMF_CODE_4M.fd',
                       '-drive', 'if=pflash,format=raw,file=' + vars_,
                       *disk,
                       '-netdev', 'tap,id=n0,ifname=tap0,script=no,downscript=no',
                       '-device', nic_device + ',netdev=n0,mac=02:76:74:72:00:02,romfile=',
                       '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x04',
                       '-monitor', 'unix:%s,server,nowait' % mon] + devices
            app = subprocess.Popen(cmd, stdout=out, stderr=subprocess.STDOUT)
            procs.append(('app', app, out))

        # OVMF alone took 65 s to reach the image on a loaded machine (load 75, 2026-12-11):
        # the image gets longer to come up than a hosted process.
        deadline = time.time() + (150 if native else 60)
        if kind == 'uefi':
            # The image probes and announces its name once leased, before any query: the
            # responder never polls the address, so it hears of the lease from the host's
            # hook or not at all. One ready line, the app's (the host prints none).
            if not wait_output(out, 'ready: vtr.local serving HTTP', deadline):
                raise RuntimeError('no "ready: vtr.local serving HTTP" before any query')
            if count_output(out, 'ready: ') != 1:
                raise RuntimeError('%d ready lines from the image' % count_output(out, 'ready: '))
        addr = netns.resolve(NAME, deadline)  # legacy unicast query, cross-checked with dig
        t_resolved = time.time() - started
        if kind != 'linux-sockets' and not addr.startswith('192.168.100.'):
            raise RuntimeError('resolved to %s, not a DHCP address' % addr)
        if board == '3b':
            check_sd(out, sd_card)
        if idle:
            check_idle(out, phy_polls=kind == 'kernel' and not board)
            print('M1 %s idle ok: %s.local -> %s' % (kind, NAME, addr))
            return
        if kind == 'linux-sockets' and addr != HOST_ADDR:
            raise RuntimeError('resolved to %s, expected %s' % (addr, HOST_ADDR))
        if kind == 'linux-sockets':
            # Nagle's algorithm would hold an answer's end until the client's delayed ACK.
            at_once = listener_options.nodelay(app.pid)
            if not all(at_once.get(port) for port in ((80, 443) if https else (80,))):
                raise RuntimeError('TCP_NODELAY by listening port: %r' % at_once)
        up1, body1 = get('http://%s/' % addr)
        time.sleep(1.0)
        up2, body2 = get('http://%s/' % addr)
        if up2 - up1 < 900:
            raise RuntimeError('uptime did not advance: %d then %d' % (up1, up2))
        if 'requests: 2' not in body2:
            raise RuntimeError('request counter wrong: %r' % body2)
        # A second, independent HTTP client (Python's http.client) on one kept-alive
        # connection: two requests, the second a 404.
        c = http.client.HTTPConnection(addr, 80, timeout=5)
        c.request('GET', '/')
        r = c.getresponse()
        if r.status != 200 or b'Hello from vtr!' not in r.read():
            raise RuntimeError('http.client GET / failed: %d' % r.status)
        # Date only where the composition has a wall clock (RFC 9110 6.6.1).
        date = r.getheader('Date')
        if native and date is not None:
            raise RuntimeError('clockless image sent Date: %s' % date)
        if not native:
            import email.utils
            if date is None or abs(email.utils.parsedate_to_datetime(date).timestamp() -
                                   time.time()) > 5:
                raise RuntimeError('missing or wrong Date: %r' % date)
        c.request('GET', '/nope')
        r = c.getresponse()
        r.read()
        if r.status != 404:
            raise RuntimeError('http.client GET /nope: %d' % r.status)
        # Methods other than GET and HEAD (RFC 9110 9.1, 10.2.1).
        c.request('POST', '/', body=b'x')
        r = c.getresponse()
        r.read()
        if r.status != 405 or r.getheader('Allow') != 'GET, HEAD':
            raise RuntimeError('http.client POST /: %d, Allow %r' %
                               (r.status, r.getheader('Allow')))
        c.request('BREW', '/')
        r = c.getresponse()
        r.read()
        if r.status != 501:
            raise RuntimeError('http.client BREW /: %d' % r.status)
        if shipped:
            # No /stats route, and nothing listening on the discard and chargen ports.
            c.request('GET', '/stats')
            r = c.getresponse()
            r.read()
            if r.status != 404:
                raise RuntimeError('shipped build serves /stats: %d' % r.status)
            for port in (9, 19):
                try:
                    socket.create_connection((addr, port), timeout=3).close()
                except ConnectionRefusedError:
                    continue
                raise RuntimeError('shipped build accepts TCP port %d' % port)
        c.close()
        if https:
            check_https(addr, ca, shipped, cpu_has_aes() if kind.startswith('linux-') else None)
        if not shipped:
            check_frames(native, addr)
        # ICMP echo and a 404 through the same path.
        if kind != 'linux-sockets':
            subprocess.run(['ping', '-c', '1', '-W', '2', addr], check=True, capture_output=True)
        if mon:
            # Carrier loss and return: reported by the image, the lease confirmed, served again.
            # The kernel image polls its PHY once a second (QEMU's GEM raises no interrupt
            # for a PHY change), under TCG: it gets longer to notice.
            # The boot banner may say "link up" too: a report counts only if it is new.
            notice = 15 if kind == 'kernel' else 5
            # On UEFI the responder hears of the return from the host's link hook: its
            # probes count (in /stats, the test images) grows.
            probes = mdns_probes(addr) if kind == 'uefi' and not shipped else None
            downs, ups = count_output(out, 'link down'), count_output(out, 'link up')
            monitor(mon, 'set_link n0 off')
            if not wait_output(out, 'link down', time.time() + notice, downs):
                raise RuntimeError('no "link down" from the image')
            time.sleep(1.0)
            monitor(mon, 'set_link n0 on')
            linked = time.time()
            if not wait_output(out, 'link up', time.time() + notice, ups):
                raise RuntimeError('no "link up" from the image')
            # The responder probes its name again on link return (RFC 6762 13) and answers
            # nothing while it does; let that finish (about 1 s, noticed within 1 s).
            time.sleep(3.0)
            again = netns.resolve(NAME, time.time() + 30)
            if again != addr:
                raise RuntimeError('address changed across the link flap: %s -> %s' % (addr, again))
            if probes is not None and mdns_probes(addr) <= probes:
                raise RuntimeError('mDNS did not probe again after the link returned')
            get('http://%s/' % addr)
            if https:
                get_https(addr, ca)
            acks = dns.read_log().count('DHCPACK(tap0) ' + addr)
            if acks < 2:
                raise RuntimeError('lease not confirmed after link return (%d DHCPACKs)' % acks)
            if kind == 'uefi':
                # The probes after the return name the name served already, so no second
                # ready line once the responder serves again (probes, two announcements a
                # second apart and a second more: about 4 s after the return).
                time.sleep(max(0.0, linked + 6.0 - time.time()))
                if count_output(out, 'ready: ') != 1:
                    raise RuntimeError('%d ready lines after the link returned, wanted 1' %
                                       count_output(out, 'ready: '))
        # A clean stop: the hosted builds stop their tasks and drain the executor before
        # tearing down (a task resumed by the ring's destructor after the executor was
        # gone was a use after free that this exit status did not show).
        # An idle connection is open across the stop: its task waits on a deadline.
        idle = socket.create_connection((addr, 80), timeout=5)
        time.sleep(0.2)
        for title, p, o in procs:
            if title == 'app' and not native and p.poll() is None:
                p.terminate()
                try:
                    code = p.wait(10)
                except subprocess.TimeoutExpired:
                    raise RuntimeError('the app did not stop within 10 s of SIGTERM')
                if code != 0:
                    raise RuntimeError('the app exited with %d after SIGTERM' % code)
        idle.close()
        if capture and capture.problem():
            raise RuntimeError('TCP metadata collector: ' + capture.problem())
        print(body2, end='')
        print('M1 %s ok: %s.local -> %s, uptime %d -> %d ms, ready (resolved) after %.2f s'
              % (kind, NAME, addr, up1, up2, t_resolved))
    except Exception as e:  # noqa: BLE001
        if capture:
            capture.stop()
            logs.append(('TCP controls before application cleanup', capture.evidence(str(e))))
        for title, p, o in procs:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(5)
                except subprocess.TimeoutExpired:
                    p.kill()
            o.seek(0)
            logs.append((title, o.read()))
        if dns:
            logs.append(('dnsmasq', dns.read_log()))
        fail(str(e), logs)
    finally:
        if capture:
            capture.stop()
        for title, p, o in procs:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(5)
                except subprocess.TimeoutExpired:
                    p.kill()
        if dns:
            dns.stop()
    for title, p, o in procs:
        o.seek(0)
        sys.stdout.write(o.read())


if __name__ == '__main__':
    main()
