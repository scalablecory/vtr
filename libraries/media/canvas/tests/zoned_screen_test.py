#!/usr/bin/env python3
"""The zoned display's pixels read back (ctest canvas_zoned_screen): the zoned_display example saves
its screen, and tools/test-runner/screen_text.py's zone reader, which the QEMU tests read
screendumps with, must find in it what zoned_screen.txt holds: the status bar (the host's text, and
at its right the operations in flight and served, no busy share: the example gives none), each
lane's bars by sub-row (HTTP's live stream, its other requests in the badge: every lane has a bar,
so none has room to grow), and each zone's lines with their marks (live, done, failed, event),
categories, labels and states as drawn (a state cut with an ellipsis where its column ends).

    zoned_screen_test.py EXAMPLE
"""
import importlib.util
import os
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]


def main(argv):
    spec = importlib.util.spec_from_file_location(
        'screen_text', ROOT / 'tools' / 'test-runner' / 'screen_text.py')
    screen_text = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(screen_text)
    with tempfile.TemporaryDirectory() as tmp:
        ppm = os.path.join(tmp, 'screen.ppm')
        subprocess.run([argv[1], ppm], check=True, stdout=subprocess.DEVNULL, timeout=60)
        # The example's six lanes in the zones Web 9, then Network 9 with Time beside it.
        return screen_text.main(['--ppm', ppm, '--zones', '6:9:9|3',
                                 '--expect', str(HERE / 'zoned_screen.txt')])


if __name__ == '__main__':
    sys.exit(main(sys.argv))
