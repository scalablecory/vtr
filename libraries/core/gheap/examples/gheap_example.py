"""Starts gheap_example, whose command is this script's arguments, and prints what a terminal
would show, the panic included, without the path of the source line it names."""
import re
import subprocess
import sys

ran = subprocess.run(sys.argv[1:], capture_output=True, text=True, timeout=20)
if ran.returncode == 0:
    sys.exit('it ended well: %s' % ran.stdout)
sys.stdout.write(ran.stdout + re.sub(r'\(\S*/(\S+:)\d+\)', r'(\1...)', ran.stderr))
