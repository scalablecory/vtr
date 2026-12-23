"""TCP metadata collector fixtures own their processes and output directories."""
import fcntl
import importlib.util
import os
from pathlib import Path
import select
import signal
import subprocess
import sys
import unittest
from unittest import mock

SPEC = importlib.util.spec_from_file_location(
    'tcp_control_test_subject', Path(__file__).resolve().parents[1] / 'netns/tcp_control.py')
tcp_control = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(tcp_control)


# Bounds a broken run alone; no test waits it out or passes because of it.
WAIT = 60
# A collector that ends well once told to stop. It takes the signal between its writes, as
# tcpdump does: a Python handler that ran inside the first print's flush would print into
# the same buffer, which is an error, and exit 1.
COLLECTOR = '''
import signal, sys
signal.pthread_sigmask(signal.SIG_BLOCK, [signal.SIGINT])
print("listening on any, link-type LINUX_SLL2 (Linux cooked v2), snapshot length 60 bytes",
      file=sys.stderr, flush=True)
signal.sigwait([signal.SIGINT])
print("4096 packets captured\\n3 packets dropped by kernel", file=sys.stderr, flush=True)
'''


def signal_on_write(child):
    """Has the kernel send CHILD a SIGINT during its every write to stderr, the earliest a
    parent that reads the readiness line can stop it."""
    fd = child.stderr.fileno()
    fcntl.fcntl(fd, fcntl.F_SETOWN, child.pid)
    fcntl.fcntl(fd, fcntl.F_SETSIG, signal.SIGINT)
    fcntl.fcntl(fd, fcntl.F_SETFL, fcntl.fcntl(fd, fcntl.F_GETFL) | os.O_ASYNC)


class Capture(unittest.TestCase):
    def test_successful_collector_reaps_and_reports_packet_cap_and_kernel_drops(self):
        self.stop_a_good_collector(lambda child: None)

    def test_a_stop_that_lands_in_the_readiness_write_ends_the_collector_well(self):
        self.stop_a_good_collector(signal_on_write)

    def stop_a_good_collector(self, prepare):
        children = []
        real_popen = subprocess.Popen

        def launch(command, **kwargs):
            self.assertEqual(command[command.index('-s') + 1], '60')  # as COLLECTOR says
            child = real_popen([sys.executable, '-c', COLLECTOR], **kwargs)
            children.append(child)
            told = []
            send, communicate = child.send_signal, child.communicate

            def checked_communicate(timeout):
                # One that nobody told to stop never ends: no need to wait and see.
                if not told and prepare is not signal_on_write:
                    raise subprocess.TimeoutExpired(child.args, timeout)
                return communicate(timeout=timeout)

            child.send_signal = lambda number: (told.append(number), send(number))
            child.communicate = checked_communicate
            prepare(child)
            return child

        try:
            with mock.patch.object(tcp_control.subprocess, 'Popen', launch):
                capture = tcp_control.Capture(443, families=(4,), wait=WAIT)
            self.assertTrue(capture.children[0]['ready'])
            text = capture.stop()
            self.assertEqual(children[0].returncode, 0)
            self.assertIsNone(capture.problem())
            self.assertIn('kernel_drops=3', text)
            self.assertIn('packet_cap_reached=True', text)
        finally:
            for child in children:
                if child.poll() is None:
                    try:
                        child.kill()
                    except ProcessLookupError:
                        pass
                child.wait(timeout=WAIT)

    def test_command_contract_retention_and_cleanup(self):
        children, commands = [], []
        real_popen = subprocess.Popen

        def launch(command, **kwargs):
            commands.append(command)
            snapshot = int(command[command.index('-s') + 1])
            packet = ('1.0 lo In IP6 ::1.1234 > ::1.443: Flags [R.], seq 771, ack 2, length 0'
                      if snapshot == 80 else
                      '1.0 lo In IP 127.0.0.1.1234 > 127.0.0.1.443: '
                      'Flags [R.], seq 771, ack 2, length 0')
            read_fd, write_fd = os.pipe()
            script = ('import os,signal,sys; signal.signal(signal.SIGINT,signal.SIG_IGN); '
                      'print("listening on any, link-type LINUX_SLL2 (Linux cooked v2), '
                      'snapshot length %d bytes",file=sys.stderr,flush=True); '
                      'print(%r,flush=True); '
                      'print("OLD"+"x"*100000,flush=True); '
                      'os.write(%d,b"R"); signal.pause()' % (snapshot, packet, write_fd))
            child = real_popen([sys.executable, '-c', script], pass_fds=(write_fd,), **kwargs)
            children.append(child)
            if len(children) == 1:
                real_kill = child.kill

                def raced_kill():
                    real_kill()
                    raise ProcessLookupError('already exited')

                child.kill = raced_kill
            real_communicate = child.communicate
            first = True

            def first_stop_timeout(timeout):
                nonlocal first
                if first:
                    first = False
                    raise subprocess.TimeoutExpired(child.args, timeout)
                return real_communicate(timeout=timeout)

            child.communicate = first_stop_timeout
            os.close(write_fd)
            try:
                self.assertTrue(select.select([read_fd], [], [], WAIT)[0])
                self.assertEqual(os.read(read_fd, 1), b'R')
            finally:
                os.close(read_fd)
            return child

        try:
            with mock.patch.object(tcp_control.subprocess, 'Popen', launch):
                capture = tcp_control.Capture(8443, wait=WAIT)
            text = capture.stop()
            self.assertTrue(all(child.returncode is not None for child in children))
            self.assertIsNotNone(capture.problem())
            self.assertEqual(capture.stop(), text)
            self.assertIn('collector kill: ProcessLookupError', text)
            self.assertTrue(all(entry['ready'] for entry in capture.children))
            selected = capture.evidence('TCP local=[127.0.0.1]:1234 remote=[127.0.0.1]:443')
            self.assertIn('primary_packets=1', selected)
            self.assertIn('--- primary control ---\n1.0 lo In IP', selected)
            sock = mock.Mock()
            sock.getsockname.return_value = ('::1', 1234, 0, 0)
            sock.getpeername.return_value = ('::1', 443, 0, 0)
            selected6 = capture.evidence(tcp_control.tuple_of(sock)).split('TCP control IPv6:')[1]
            self.assertIn('primary_packets=1', selected6)
            self.assertIn('--- primary control ---\n1.0 lo In IP6 ::1.1234', selected6)
            self.assertIn('kernel_drops=unknown', selected)
            self.assertIn('seq 771', text)
            self.assertNotIn('OLD', text)
            self.assertLess(len(text), 133000)
            self.assertFalse(os.path.exists(capture.directory.name))
            self.assertEqual(len(commands), 2)
            for command, family, snapshot in zip(commands, ('ip', 'ip6'), ('60', '80')):
                self.assertIn('--immediate-mode', command)
                self.assertEqual(command[command.index('-y') + 1], 'LINUX_SLL2')
                self.assertEqual(command[command.index('-s') + 1], snapshot)
                self.assertEqual(command[command.index('-c') + 1], '4096')
                self.assertEqual(command[-1], family + ' and tcp and port 8443')
        finally:
            for child in children:
                if child.poll() is None:
                    try:
                        child.kill()
                    except ProcessLookupError:
                        pass
                child.wait(timeout=WAIT)

    def test_start_failure_is_reported_without_preventing_the_caller(self):
        with mock.patch.object(tcp_control.subprocess, 'Popen',
                               side_effect=OSError('missing tool')):
            capture = tcp_control.Capture(443, families=(4,))
        self.assertIn('missing tool', capture.stop())
        self.assertIn('missing tool', capture.problem())

    def test_wrong_capture_profile_and_failed_exit_are_visible(self):
        real_popen = subprocess.Popen

        def launch(command, **kwargs):
            return real_popen([sys.executable, '-c',
                               'import sys; print("wrong profile",file=sys.stderr); sys.exit(2)'],
                              **kwargs)

        with mock.patch.object(tcp_control.subprocess, 'Popen', launch):
            capture = tcp_control.Capture(443, families=(4,), wait=WAIT)
        self.assertIn('readiness/profile unknown', capture.problem())
        self.assertIn('exit 2', capture.problem())


if __name__ == '__main__':
    unittest.main()
