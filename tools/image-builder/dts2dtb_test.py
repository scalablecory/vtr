#!/usr/bin/env python3
"""Tests of dts2dtb.py's DTS subset: cell expressions (the shifts it documents), bad
expressions refused with an error rather than a traceback, and /memreserve/ entries.

usage: dts2dtb_test.py
"""
import importlib.util
import os
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SPEC = importlib.util.spec_from_file_location('dts2dtb', os.path.join(HERE, 'dts2dtb.py'))
dts2dtb = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(dts2dtb)


def cells(text, prop='a'):
    root, _ = dts2dtb.parse(text)
    for name, parts in root.props:
        if name == prop:
            return b''.join(p[1] for p in parts)
    raise KeyError(prop)


class Expressions(unittest.TestCase):
    def test_shifts(self):
        self.assertEqual(cells('/dts-v1/; / { a = <(1 << 4) (0x100 >> 4)>; };'),
                         struct.pack('>II', 16, 16))

    def test_operators(self):
        self.assertEqual(cells('/dts-v1/; / { a = <((2 + 3) * 4 | 1) (~0 & 0xff)>; };'),
                         struct.pack('>II', 21, 255))

    def test_bad_expression_is_an_error(self):
        for bad in ('(1 < < 4)', '(1 <)', '(1 < 4)'):
            with self.assertRaises(dts2dtb.Error, msg=bad):
                cells('/dts-v1/; / { a = <%s>; };' % bad)

    def test_main_reports_without_a_traceback(self):
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, 't.dts')
            with open(src, 'w') as f:
                f.write('/dts-v1/; / { a = <(1 <)>; };')
            r = subprocess.run([sys.executable, os.path.join(HERE, 'dts2dtb.py'), src,
                                os.path.join(d, 't.dtb')], capture_output=True, text=True)
            self.assertEqual(r.returncode, 1)
            self.assertIn('bad expression', r.stderr)
            self.assertNotIn('Traceback', r.stderr)


class Reservations(unittest.TestCase):
    def test_memreserve_in_the_blob(self):
        root, mem = dts2dtb.parse('/dts-v1/; /memreserve/ 0x1000 0x2000; / { };')
        self.assertEqual(mem, [(0x1000, 0x2000)])
        blob = dts2dtb.compile_tree(root, mem)
        off = struct.unpack_from('>I', blob, 16)[0]
        self.assertEqual(struct.unpack_from('>QQQQ', blob, off), (0x1000, 0x2000, 0, 0))


if __name__ == '__main__':
    unittest.main()
