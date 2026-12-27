"""Runs hatproto_say (the program given) with a command for the HAT, and then with one that is
none, of which the HAT must hear nothing."""
import pathlib
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
import example_trouble  # noqa: E402

program = sys.argv[1]
subprocess.run([program, 'BAUD', '230400'], check=True)
example_trouble.refused([program, 'baud,1'], 'no command')  # what it prints would show here
example_trouble.reports_lost_output([program, 'BAUD', '230400'])
