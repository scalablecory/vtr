"""Starts malloc_shim_example, whose command is this script's arguments, first as it is and then
with the shim, which lies beside it, preloaded. Prints both command lines and what a terminal
shows, without the path of the source line that a panic names."""
import os
import pathlib
import re
import subprocess
import sys

program = pathlib.Path(sys.argv[-1])
shim = program.parent / 'vtr_malloc_shim_preload.so'
for preload in ('', str(shim)):
    env = dict(os.environ, LD_PRELOAD=preload)
    ran = subprocess.run(sys.argv[1:], capture_output=True, text=True, timeout=20, env=env)
    print('$ %s./notebook' % ('LD_PRELOAD=./%s ' % shim.name if preload else ''))
    sys.stdout.write(ran.stdout + re.sub(r'\(\S*/(\S+:)\d+\)', r'(\1...)', ran.stderr))
