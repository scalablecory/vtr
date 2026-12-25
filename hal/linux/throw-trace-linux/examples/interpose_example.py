"""Runs the program that this script's arguments name, which has no names in it, and has
tools/symbolize/symbolize.py name the addresses of its trace, as one does at home:

    symbolize.py bakery trace.txt

Printed are the exception and the program's own functions, without what differs between
compilers: the addresses, the C++ library's functions, and the arguments."""
import pathlib
import re
import subprocess
import sys

SYMBOLIZE = pathlib.Path(__file__).resolve().parents[4] / 'tools/symbolize/symbolize.py'

program = sys.argv[-1]
ran = subprocess.run(sys.argv[1:], capture_output=True, text=True, timeout=20, check=True)
named = subprocess.run([sys.executable, SYMBOLIZE, program], input=ran.stderr, text=True,
                       capture_output=True, timeout=20, check=True).stdout
print(named.splitlines()[0])
for name, place in re.findall(r'(\w+)(?:\((?:(?! at ).)*\))? at \S*(interpose_example\.cpp:\d+)',
                              named):
    print('  %s at %s' % (name, place))
