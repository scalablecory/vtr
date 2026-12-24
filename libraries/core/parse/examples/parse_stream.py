#!/usr/bin/env python3
"""Gives parse_stream a build's colored output, one byte per write, and prints what it says."""
import subprocess
import sys

BUILD = (b'\x1b[1mlinking\x1b[0m main.o: \x1b[32mok\x1b[0m\n'
         b'\x1b[1mlinking\x1b[0m test.o: \x1b[1;31mundefined reference\x1b[0m\n')

program = subprocess.Popen(sys.argv[1:], stdin=subprocess.PIPE)
for at in range(len(BUILD)):
    program.stdin.write(BUILD[at:at + 1])
    program.stdin.flush()
program.stdin.close()
sys.exit(program.wait(timeout=30))
