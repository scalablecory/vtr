"""qemu_run.output_file: a child's output file that the test reads (seek(0), read()) while
the child writes it. The child shares the file description and its offset: a write after
the test's seek must still land at the end, not over the start of the file, and the
reader must not read through that offset, which the write moves to the end."""
from pathlib import Path
import os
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

    def test_a_write_with_the_shared_offset_at_the_start_lands_at_the_end(self):
        # Any holder of the description (an older reader's seek, a tail) can leave the
        # shared offset at the start: O_APPEND still puts the child's write at the end.
        with qemu_run.output_file() as out:
            subprocess.run(['printf', 'link down\\n'], stdout=out, check=True)
            os.lseek(out.fileno(), 0, os.SEEK_SET)
            subprocess.run(['printf', 'link up\\n'], stdout=out, check=True)
            out.seek(0)
            self.assertEqual(out.read(), 'link down\nlink up\n')

    def test_a_write_between_the_seek_and_the_read_hides_nothing(self):
        # Under load the child wrote between the reader's seek(0) and its read(): the
        # write moved the shared offset to the end and a read through it gave ''.
        with qemu_run.output_file() as out:
            os.write(out.fileno(), b'cost: report taken\n')
            out.seek(0)
            os.write(out.fileno(), b'cost: done\n')
            self.assertEqual(out.read(), 'cost: report taken\ncost: done\n')
            self.assertEqual(out.read(), '')  # at the end until seek(0) again
            out.seek(0)
            self.assertEqual(out.read(), 'cost: report taken\ncost: done\n')

    def test_line_ends_come_as_text_mode_gave_them(self):
        with qemu_run.output_file() as out:
            os.write(out.fileno(), b'one\r\ntwo\rthree\n')
            out.seek(0)
            self.assertEqual(out.read(), 'one\ntwo\nthree\n')


if __name__ == '__main__':
    unittest.main()
