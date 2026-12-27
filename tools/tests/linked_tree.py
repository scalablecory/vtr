"""A build tree of a test's own with one program, `lamp`, as CMake writes it for windows-clang: a
build.ninja that ninja reads and a compile database. The compiler is a script that writes what it
was told into the file after its -o; nothing else is compiled. For the tests of what reads a
program's commands through tools/linked.py. `ninja -C BUILD lamp` makes the program, once its
sources are written: src/lamp.cpp, more.cpp, iocp_loopback_only.cpp (the guard that the tree's
Windows programs have) and libraries/net/tests/other.cpp."""
import json
from pathlib import Path
import sys

COMPILER = '''#!%s
import json, os, sys
words = sys.argv[1:]
if 'bad.cpp' in ' '.join(words):
    sys.exit('bad.cpp:1:1: error: no such thing')
out = words[words.index('-o') + 1]
if '-MF' in words:  # what the source includes, each from the first directory that has it
    source, read = words[words.index('-c') + 1], []
    for line in open(source) if os.path.exists(source) else ():
        name = line.split('<')[-1].split('>')[0]
        read += [p for p in (w[2:] + '/' + name for w in words if w[:2] == '-I')
                 if os.path.isfile(p)][:1]
    open(words[words.index('-MF') + 1], 'w').write(out + ': ' + ' '.join([source, *read]) + '\\n')
if 'refused' in out:
    sys.exit(1)
open(out, 'w').write(json.dumps([os.getcwd(), words]))
os.chmod(out, 0o755)
''' % sys.executable

NINJA = '''
rule CC
  command = %(cc)s -I%(src)s/include -MF $out.d -c $in -o $out
  depfile = $out.d
  deps = gcc
rule LINK
  command = : && %(cc)s -O2 $in -o $out -Xlinker /pdb:v/lamp/lamp.pdb -Xlinker %(more)s $
    v/net/vtr_net.lib && :
rule STAMP
  command = touch $out
build v/lamp/CMakeFiles/lamp.dir/lamp.cpp.obj: CC %(src)s/lamp.cpp
build v/lamp/CMakeFiles/lamp.dir/more.cpp.obj: CC %(src)s/more.cpp
build v/lamp/CMakeFiles/lamp.dir/__/net/tests/iocp_loopback_only.cpp.obj: CC $
    %(src)s/iocp_loopback_only.cpp
build v/lamp/lamp.exe: LINK v/lamp/CMakeFiles/lamp.dir/lamp.cpp.obj $
    v/lamp/CMakeFiles/lamp.dir/more.cpp.obj $
    v/lamp/CMakeFiles/lamp.dir/__/net/tests/iocp_loopback_only.cpp.obj%(rsp)s | v/net/vtr_net.lib
build v/net/CMakeFiles/net.dir/other.cpp.obj: CC %(src)s/../libraries/net/tests/other.cpp
build v/net/vtr_net.lib: STAMP v/net/CMakeFiles/net.dir/other.cpp.obj
build lamp: phony v/lamp/lamp.exe
build both: phony v/lamp/lamp.exe v/net/vtr_net.lib
build stamp: phony v/net/vtr_net.lib
'''
OBJECTS = ['v/lamp/CMakeFiles/lamp.dir/' + n + '.obj' for n in (
    'lamp.cpp', 'more.cpp', '__/net/tests/iocp_loopback_only.cpp')]


def make(root, preset='windows-clang', more='/implib:v/lamp/lamp.lib', rsp=''):
    """The build directory of `preset` below `root`, whose sources are in `root`/src."""
    root = Path(root)
    build = root / 'build' / preset
    build.mkdir(parents=True)
    (root / 'src').mkdir(exist_ok=True)
    cc = root / 'cc'
    cc.write_text(COMPILER)
    cc.chmod(0o755)
    words = {'cc': cc, 'src': root / 'src', 'more': more, 'rsp': rsp}
    (build / 'build.ninja').write_text(NINJA % words)
    (build / 'compile_commands.json').write_text(json.dumps([
        {'directory': str(build), 'file': '%s/%s' % (root, source), 'output': output,
         'command': '%s -I%s/src/include -Dx=%d -MD -MF %s.d -o %s -c %s/%s' % (
             cc, root, source.startswith('src/'), output, output, root, source)}
        for source, output in [
            ('libraries/net/tests/other.cpp', 'v/net/CMakeFiles/net.dir/other.cpp.obj'),
            *zip(('src/lamp.cpp', 'src/more.cpp', 'src/iocp_loopback_only.cpp'), OBJECTS)]]))
    return build


def built(path):
    """(the directory, the words) with which the compiler wrote the file `path`."""
    return json.loads(Path(path).read_text())
