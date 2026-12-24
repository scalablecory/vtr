"""Starts interpose_example, whose command is this script's arguments, and has binutils'
addr2line name the places that it prints, as one does at home with the unstripped program:

    addr2line -Cfpsi -e interpose_example 0x22f7

Printed is each place's function, without its arguments and its line, which differ between
compilers. Functions of the libraries are left out."""
import re
import subprocess
import sys

program = sys.argv[-1]
ran = subprocess.run(sys.argv[1:], capture_output=True, text=True, timeout=20, check=True)
for line in ran.stdout.splitlines():
    if not line.startswith('  0x'):
        print(line)
        continue
    named = subprocess.run(['addr2line', '-Cfpsi', '-e', program, line.strip()],
                           capture_output=True, text=True, timeout=20, check=True).stdout
    outermost = named.splitlines()[-1].replace(' (inlined by) ', '')
    function = re.match(r'[\w:]+', outermost)
    if function and not function[0].startswith(('std::', '_start')):
        print('  ' + function[0])
