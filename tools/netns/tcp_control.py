"""Bounded TCP control evidence for namespace tests, without application payload.

tcpdump is an established test tool (decision 0008). Force Linux cooked v2: its
20-byte header plus the minimum IP and TCP headers fills the 60/80-byte snapshots.
IPv4 and IPv6 need separate captures so an IPv6 snapshot cannot retain IPv4 data.
Collector failures are evidence too; callers still run their functional assertions.
"""
import os
import re
import select
import signal
import subprocess
import tempfile
import time


def tuple_of(sock):
    """Public connection identity before TLS wrapping takes ownership of the socket."""
    try:
        local, remote = sock.getsockname(), sock.getpeername()
        return 'TCP local=[%s]:%d remote=[%s]:%d' % (local[0], local[1], remote[0], remote[1])
    except OSError:
        return 'TCP tuple unavailable'


def bounded(text, limit):
    if len(text) <= limit:
        return text
    half = limit // 2
    return text[:half] + '\n[OUTPUT TRUNCATED; coverage partial]\n' + text[-half:]


class Capture:
    """Own bounded collectors; failed diagnostics never replace a functional failure.
    WAIT: the most seconds a collector has to be ready, and again to end."""

    def __init__(self, port, families=(4, 6), wait=3):
        self.wait = wait
        self.children = []
        self.errors = []
        self.stopped = False
        self.directory = None
        try:
            self.directory = tempfile.TemporaryDirectory(prefix='vtr-tcp-control-')
        except OSError as error:
            self.errors.append('collector storage: %s' % str(error)[:256])
            return
        for family in families:
            snapshot = 60 if family == 4 else 80
            path = os.path.join(self.directory.name, str(family))
            command = ['tcpdump', '--immediate-mode', '-Z', 'root', '-i', 'any',
                       '-y', 'LINUX_SLL2', '-nn',
                       '-tt', '-l', '-s', str(snapshot), '-c', '4096',
                       ('ip' if family == 4 else 'ip6') + ' and tcp and port ' + str(port)]
            entry = dict(family=family, snapshot=snapshot, path=path, ready=False,
                         stderr=b'', packets=[], size=0)
            try:
                with open(path, 'wb') as output:
                    entry['proc'] = subprocess.Popen(command, stdout=output, stderr=subprocess.PIPE)
                self.children.append(entry)
                # Confirm capture before returning to the caller's diagnosed connections.
                deadline = time.monotonic() + wait
                expected = ('link-type LINUX_SLL2 (Linux cooked v2), snapshot length %d bytes'
                            % snapshot).encode()
                while len(entry['stderr']) < 8192 and time.monotonic() < deadline:
                    pipe = entry['proc'].stderr
                    if not select.select([pipe], [], [], max(0, deadline - time.monotonic()))[0]:
                        break
                    data = os.read(pipe.fileno(), 4096)
                    if not data:
                        break
                    entry['stderr'] += data
                    if expected in entry['stderr'] and b'listening on any' in entry['stderr']:
                        entry['ready'] = True
                        entry['ready_at'] = time.time()
                        break
                if not entry['ready']:
                    self.errors.append('IPv%d collector readiness/profile unknown' % family)
            except OSError as error:
                self.errors.append('IPv%d collector start: %s' % (family, str(error)[:256]))

    def stop(self):
        """Attempt every cleanup even if one collector fails or races its exit."""
        if self.stopped:
            return self.evidence()
        self.stopped = True
        for entry in self.children:
            proc, family = entry['proc'], entry['family']
            try:
                if proc.poll() is None:
                    proc.send_signal(signal.SIGINT)
                _, diagnostic = proc.communicate(timeout=self.wait)
                entry['stderr'] += diagnostic or b''
            except (OSError, subprocess.TimeoutExpired) as error:
                self.errors.append('IPv%d collector stop: %s' % (family, type(error).__name__))
                try:
                    if proc.poll() is None:
                        proc.kill()
                except OSError as terminal:
                    self.errors.append('IPv%d collector kill: %s'
                                       % (family, type(terminal).__name__))
                try:
                    _, diagnostic = proc.communicate(timeout=self.wait)
                    entry['stderr'] += diagnostic or b''
                except (OSError, subprocess.TimeoutExpired) as terminal:
                    self.errors.append('IPv%d collector terminal: %s'
                                       % (family, type(terminal).__name__))
            entry['rc'] = proc.returncode
            if proc.returncode != 0:
                self.errors.append('IPv%d collector exit %s' % (family, proc.returncode))
            try:
                with open(entry['path'], 'rb') as source:
                    entry['size'] = os.fstat(source.fileno()).st_size
                    text = source.read(1048576).decode('utf-8', 'replace')
                entry['packets'] = [line for line in text.splitlines()
                                    if re.match(r'^\d+\.\d+ .*\bIP6? ', line)]
            except OSError as error:
                self.errors.append('IPv%d collector read: %s' % (family, type(error).__name__))
        if self.directory:
            try:
                self.directory.cleanup()
            except OSError as error:
                self.errors.append('collector cleanup: %s' % type(error).__name__)
        return self.evidence()

    def evidence(self, primary=''):
        """Preserve primary-flow control before unrelated noise, with explicit coverage."""
        if not self.stopped:
            self.stop()
        found = re.search(r'TCP local=\[([^]]+)\]:(\d+) remote=\[([^]]+)\]:(\d+)', primary)
        flow = {found[1] + '.' + found[2], found[3] + '.' + found[4]} if found else None
        parts = []
        for entry in self.children:
            packets = entry['packets']
            diagnostic = entry['stderr'].decode('utf-8', 'replace')
            captured = re.search(r'(\d+) packets captured', diagnostic)
            dropped = re.search(r'(\d+) packets dropped by kernel', diagnostic)
            primary_packets, controls = [], []
            for line in packets:
                endpoints = re.search(r'\bIP6? (\S+) > (\S+):', line)
                if endpoints and flow == {endpoints[1], endpoints[2]}:
                    primary_packets.append(line)
                if re.search(r'Flags \[[^]]*[SFR]', line):
                    controls.append(line)
            primary_control = [line for line in primary_packets
                               if re.search(r'Flags \[[^]]*[SFR]', line)]
            parts.append('TCP control IPv%d: ready=%s ready_at=%s rc=%s packet_cap=4096 '
                         'file_bytes=%d read_cap=1048576 file_truncated=%s '
                         'primary_tuple=%s primary_packets=%d captured=%s kernel_drops=%s '
                         'packet_cap_reached=%s\n'
                         % (entry['family'], entry['ready'], entry.get('ready_at'),
                            entry.get('rc'),
                            entry['size'], entry['size'] > 1048576, bool(flow),
                            len(primary_packets),
                            captured[1] if captured else 'unknown',
                            dropped[1] if dropped else 'unknown',
                            int(captured[1]) >= 4096 if captured else 'unknown'))
            parts.append(bounded(diagnostic, 2048))
            parts.append('--- primary control ---\n' + bounded('\n'.join(primary_control), 16000))
            parts.append('--- primary packets ---\n' + bounded('\n'.join(primary_packets), 32000))
            parts.append('--- other/control context ---\n' + bounded('\n'.join(controls), 16000))
        return '\n'.join(parts + self.errors)

    def problem(self):
        self.stop()
        return '; '.join(self.errors) or None
