"""`frames.py list --image PRESET TARGET`: the coroutine frames of an image, whose build has no
debug information that could tell them.

The image is built as it is. Then each of its sources and of those of its libraries that has a
coroutine in it is compiled again with `-g` beside what the preset compiles it with, in
build/frames/; `-g` changes no code, so these are the frames of the image. The image is not linked
again: its own symbols say which of them are in it, for the linker drops what nothing calls. A frame
that is elided into one of these is in it too, though it has no function of its own.

One frame is not told: that of a coroutine whose frame Clang elides into a plain function and whose
every part it inlines there too, for no symbol is left that says it is in the image. It takes no
memory from a pool: its bytes are on the stack of that function."""
from concurrent.futures import ThreadPoolExecutor
import os
import re
import shutil
import subprocess
import sys

import try_copy  # noqa: E402  puts tools/ on the path

import linked  # noqa: E402
from mutate import held  # noqa: E402
import processors  # noqa: E402

NM = 'llvm-nm-20'
# The parts that a compiler splits a coroutine into: Clang's, then GCC's.
PART = re.compile(r'\.(?:resume|destroy|cleanup|actor)(?:\.|$)')
SUFFIX = re.compile(r'\.(?:Frame|coro_frame_ty)$')


def symbols(path, where):
    p = subprocess.run([NM, '--format=just-symbols', path], cwd=where, capture_output=True,
                       text=True)
    if p.returncode:
        raise try_copy.Bad('%s cannot read %s: %s' % (NM, path, p.stderr.strip()[-200:]))
    return p.stdout.split()


def compiled_again(program, out, jobs):
    """The objects with debug information, in the folder `out`, of those with a coroutine."""
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)

    def again(item):
        i, old = item
        if not any(PART.search(s) for s in symbols(old, program.dir)):
            return None
        unit, new = program.units[old], os.path.join(out, '%d.o' % i)
        try_copy.run([*program.compile(unit), '-g', '-c', unit['file'], '-o', new],
                     unit['directory'], (os.path.basename(unit['file']), 'compile with -g'))
        return new
    with ThreadPoolExecutor(jobs) as pool:
        return [new for new in pool.map(again, enumerate(program.every_object())) if new]


def linked_ones(structs, names):
    """Those of `structs` that the program with the symbols `names` has: the frames of its
    coroutines, and those that these hold."""
    has = {PART.split(n, maxsplit=1)[0] for n in names}
    held_by, todo = {}, []
    for s in structs:
        held_by.setdefault(s['name'], []).append(s)
        if s['name'] and SUFFIX.search(s['name']) and SUFFIX.sub('', s['name']) in has:
            todo.append(s['name'])
    seen = set()
    while todo:
        name = todo.pop()
        if name in seen:
            continue
        seen.add(name)
        todo += [m['type'] for s in held_by.get(name, ()) for m in s['members']
                 if SUFFIX.search(m['type'])]
    return [s for s in structs if s['name'] in seen]


def structs_of(preset, target, read):
    """The structures of the frames in the image; `read(path)`: frames.read_binary. Raises
    try_copy.Bad or linked.Unknown, and returns None when the image does not build."""
    import check
    why = held.refusal(try_copy.ROOT)  # it would build a mutant
    if why:
        raise try_copy.Bad(why)
    if preset not in check.preset_names():
        raise try_copy.Bad('no preset %r; there are: %s' % (preset, ', '.join(
            check.preset_names())))
    if not check.build(preset, [target]):
        return None
    program = linked.Program(os.path.join(try_copy.ROOT, 'build', preset), target)
    objects = compiled_again(program, os.path.join(
        try_copy.ROOT, 'build', 'frames', '%s-%s-g' % (preset, target)), processors.build_jobs())
    found = linked_ones([s for o in objects for s in read(o)],
                        symbols(program.output, program.dir))
    print('[ok] %s on %s: %d source(s) with a coroutine compiled again with -g' % (
        target, preset, len(objects)), file=sys.stderr)
    return found
