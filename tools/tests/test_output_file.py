"""qemu_run.output_file: a child's output file that the test reads (seek(0), read()) while
the child writes it. The child shares the file description and its offset, so a write
after the test's seek must still land at the end, not over the start of the file."""
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools' / 'test-runner'))
import qemu_run  # noqa: E402


class OutputFile(unittest.TestCase):
    def test_a_write_after_the_reader_seeks_to_the_start_lands_at_the_end(self):
        # The order a loaded machine produced: the reader seeks to 0, the child writes,
        # the reader reads. Without O_APPEND the second write overwrote the first.
        with qemu_run.output_file() as out:
            subprocess.run(['printf', 'link down\\n'], stdout=out, check=True)
            out.seek(0)
            subprocess.run(['printf', 'link up\\n'], stdout=out, check=True)
            out.seek(0)
            self.assertEqual(out.read(), 'link down\nlink up\n')


if __name__ == '__main__':
    unittest.main()
