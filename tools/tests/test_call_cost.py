"""tools/footprint/call_cost.py: the list it reads, what it counts of an object, and the first
call's cost told from each further one's. The compilers are played, but for one small case."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'footprint'))
import call_cost  # noqa: E402

SIZE = '''x.o  :
section                size   addr
.group                    8      0
.text                     0      0
.text._Z1fv              20      0
.rodata.str1.1            6      0
.bss.x                    4      0
.comment                 44      0
.note.GNU-stack           0      0
.eh_frame                48      0
.debug_info             900      0
'''


def bytes_of(compiler, flags, text):
    """10 for each function, 5 for a call in it, and 100 once for what the call brings."""
    if 'nope' in text:
        raise RuntimeError('x:1: error: no nope')
    return 10 * text.count('vtr_call_cost_') + 5 * text.count('f(1);') + 100 * ('f(1);' in text)


class CallCost(unittest.TestCase):
    def told(self, text, **how):
        with tempfile.TemporaryDirectory() as d:
            Path(d, 'calls.cpp').write_text(text)
            out = io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
                try:
                    status = call_cost.main([d + '/calls.cpp'])
                except SystemExit as e:
                    status = e.code
        return status, out.getvalue()

    def test_what_the_first_call_brings_is_not_in_the_cost_of_the_next(self):
        with patch.object(call_cost, 'size_of', bytes_of):
            status, out = self.told('int f(int);\n// calls\n\n// a remark\nf(1);\n')
        self.assertEqual(status, 0)
        self.assertEqual(out.splitlines()[2:], ['         105, 5          105, 5  f(1);'])

    def test_a_statement_that_does_not_compile_fails_and_the_rest_is_told(self):
        with patch.object(call_cost, 'size_of', bytes_of):
            status, out = self.told('// calls\nnope();\nf(1);\n')
        self.assertEqual(status, 1)
        self.assertIn('error           error  nope();', out)
        self.assertIn('105, 5  f(1);', out)
        self.assertIn('[FAIL] clang: nope();\n    x:1: error: no nope\n', out)

    def test_a_file_without_a_list_is_refused(self):
        for text in ('f(1);\n', '// calls\n', '// calls\nf(1);\n// calls\n'):
            self.assertEqual(self.told(text)[0], 2, text)

    def test_only_what_a_program_loads_is_counted(self):
        self.assertEqual(call_cost.loaded(SIZE), 20 + 6 + 4 + 48)

    def test_equal_functions_stay_apart_in_a_real_object(self):
        def size(text):
            return call_cost.size_of('gcc', [], text)
        call = 'g(1); g(2); g(3); g(4);'
        first, further = call_cost.costs('int g(int);', call, size)
        self.assertGreaterEqual(further, 20)
        self.assertLessEqual(abs(first - further), 8)  # the unwind table's padding


if __name__ == '__main__':
    unittest.main()
