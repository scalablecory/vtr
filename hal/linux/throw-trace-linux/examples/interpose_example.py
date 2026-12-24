"""Starts interpose_example, whose command is this script's arguments, and has binutils'
addr2line name the places in the program, as one does at home with the unstripped program:

    ./interpose_example(+0x22f7)[0x55d0c81a22f7]    a line of the trace
    addr2line -Cfpsi -e interpose_example 0x22f7    names its function, file and line

Printed is each place's function, without its arguments and its line, which differ between
compilers. Places in the libraries are left out."""
import re
import subprocess
import sys

program = sys.argv[-1]
ran = subprocess.run(sys.argv[1:], capture_output=True, text=True, timeout=20, check=True)
for line in ran.stdout.splitlines():
    # A program linked with -no-pie has no parentheses, and its place is in the brackets.
    place = re.fullmatch(r'([^(\[]+)(?:\(\w*(?:\+(0x\w+))?\))?\[(0x\w+)\]', line)
    if not place:
        print(line)
        continue
    if place[1] != program:
        continue
    named = subprocess.run(['addr2line', '-Cfpsi', '-e', program, place[2] or place[3]],
                           capture_output=True, text=True, timeout=20, check=True).stdout
    outermost = named.splitlines()[-1].replace(' (inlined by) ', '')
    function = re.match(r'[\w:]+', outermost)
    if function and not function[0].startswith(('std::', '_start')):
        print('  ' + function[0])
