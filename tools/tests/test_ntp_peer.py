"""Local chronyd fixture shutdown, including AppArmor-denied signal handling."""
import importlib.util
from pathlib import Path
import unittest
from unittest.mock import Mock, patch

PATH = Path(__file__).resolve().parents[2] / 'examples/hello-web/tests/ntp_peer.py'
SPEC = importlib.util.spec_from_file_location('fixture_ntp_peer', PATH)
peer = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(peer)


class StopTest(unittest.TestCase):
    def fixture(self):
        fixture = peer.Chronyd.__new__(peer.Chronyd)
        fixture.proc = Mock()
        fixture.proc.poll.return_value = None
        return fixture

    @patch.object(peer.subprocess, 'run')
    def test_normal_stop_signals_only(self, run):
        fixture = self.fixture()
        fixture.stop()
        fixture.proc.terminate.assert_called_once_with()
        fixture.proc.wait.assert_called_once_with(timeout=10)
        run.assert_not_called()

    @patch.object(peer.subprocess, 'run')
    def test_denied_signal_uses_private_control_socket(self, run):
        fixture = self.fixture()
        fixture.proc.terminate.side_effect = PermissionError()
        fixture.stop()
        run.assert_called_once_with([peer.CHRONYC, '-h', peer.CONTROL, 'shutdown'],
                                    check=True, capture_output=True, timeout=5)
        fixture.proc.wait.assert_called_once_with(timeout=10)

    @patch.object(peer.subprocess, 'run')
    def test_already_stopped_is_noop(self, run):
        fixture = self.fixture()
        fixture.proc.poll.return_value = 0
        fixture.stop()
        fixture.proc.terminate.assert_not_called()
        fixture.proc.wait.assert_not_called()
        run.assert_not_called()


if __name__ == '__main__':
    unittest.main()
