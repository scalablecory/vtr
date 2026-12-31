"""For the tests of `check.py gate` that replace its steps with fakes: a gate that neither looks
at this checkout's files, this machine's load or its clock, nor reads or writes what gates here
remember (tools/gate_record.py)."""
import contextlib
import os
from pathlib import Path
import sys
import tempfile
import time
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import gate  # noqa: E402


class Alone(unittest.TestCase):
    """`prechecks`: what the checks of `precheck` say in a gate; a test may replace it."""

    def setUp(self):
        super().setUp()
        records = tempfile.TemporaryDirectory()
        self.addCleanup(records.cleanup)
        self.prechecks = self.put('prechecks', gate.gate_checks, return_value=[])
        self.put('Memory', return_value=None)
        self.put('file_ids', return_value={})
        self.put('testing_presets', side_effect=lambda cdir, usual: usual)
        self.given = self.put('presets_with_tests', return_value={})
        self.new_headers = self.put('new_headers', gate.gate_checks, return_value=[])
        self.size_steps = self.put('size_steps', gate.gate_checks, return_value={})
        self.with_users = self.put('with_users', gate.gate_checks, return_value=[])
        self.model_tests = self.put('model_tests', gate.gate_checks, return_value=[])
        self.careless_names = self.put('careless_names', gate.gate_checks, return_value=[])
        self.watch = self.put('Watch', gate.gate_watch).return_value
        self.watch.tests.return_value = contextlib.nullcontext()
        self.elsewhere = self.put('elsewhere', return_value=[])
        self.unjudged = self.put('unjudged_entries', return_value=[])
        self.older = self.put('older_entries', return_value=[])
        self.unmerged = self.put('unmerged', gate.merge_base, return_value=[])
        self.behind = self.put('behind', gate.merge_base, return_value=None)
        self.windows_note = self.put('windows_note', gate.gate_checks, return_value=None)
        self.put('deps_again', gate.gate_record, return_value=None)
        # A price is higher on a busy machine (tools/gate_price.py), which this one may be.
        self.put('getloadavg', os, return_value=(1, 1, 1))
        # The gate times each build itself, and even a fake one takes 0.1 s on a busy machine.
        self.put('time', new=Mock(wraps=time, monotonic=lambda: 0.0))
        one = patch.object(gate.gate_record, 'WHERE', records.name)
        one.start()
        self.addCleanup(one.stop)

    def put(self, name, module=gate, **how):
        one = patch.object(module, name, **how)
        self.addCleanup(one.stop)
        return one.start()
