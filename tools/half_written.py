#!/usr/bin/env python3
"""After a crash of the machine: what a build had not finished writing to the disk. `ninja` takes
such a file for built, since its name, time and often its size are there.

    tools/half_written.py [DIR...]          names them in the build/ of this checkout, or of each
                                            checkout DIR
    tools/half_written.py --delete [DIR...] deletes them there, and the next build makes them
                                            again; not while a build or a program of it runs

Half written is an object, an archive, a program, a dependency file or a file of the configuration
that is empty or begins with zeros, an ELF file whose end is missing or zeros, and any other
output of ninja's that is nothing but zeros in its first 64 KB. An output of another kind that is
empty is left alone: a stamp is so on purpose, and so are the zeros of a fuzz corpus. What is
outside a folder that ninja builds in (build/scratch) is named and never deleted. No link is
followed. A file that lost a page in its middle is not found: after such a crash a program that
behaves strangely is still deleted by hand. The compiler cache needs no look: ccache checks what
it reads, takes a broken result for none and writes it anew (4.9.1, tried with a result that was
empty, all zeros, and zeros in its middle, and with a manifest of zeros).

Exit: 0 nothing is (or is left) half written, 1 something is, 2 refused or a usage error."""
import argparse
import os
import re
import stat
import struct
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS)
import in_use  # noqa: E402

CONFIGURATION = re.compile(r'\.(ninja|cmake)$|^CMakeCache\.txt$')
PRODUCT = re.compile(r'\.(o|obj|a|lib|so(\.\d+)*|d|exe|dll|efi|elf|pcm|gch|pdb|ddi)$|' +
                     CONFIGURATION.pattern)
TREE = ('build.ninja', '.ninja_log', 'CMakeCache.txt')  # one of them marks where ninja builds
HEAD = 16
MUCH = 1 << 16


def torn(path, product=True):
    """Why the file is half written, or None. Of what is no `product` only zeros count."""
    try:
        if not os.lstat(path).st_size:
            return 'is empty' if product else None
        with open(path, 'rb', buffering=0) as f:
            head = f.read(64)
            if not head[:HEAD].strip(b'\0'):
                if product or not (head + f.read(MUCH - len(head))).strip(b'\0'):
                    return 'begins with zeros'
            elif product and head[:4] == b'\x7fELF' and end_is_missing(f, head):
                return 'has no end'
    except FileNotFoundError:
        pass  # deleted meanwhile
    return None


def end_is_missing(f, head):
    """Whether the table of sections, which linkers and assemblers put last, is not all there."""
    if len(head) < 52:
        return True
    order = '<' if head[5] == 1 else '>'
    wide = head[4] == 2
    offset, = struct.unpack_from(order + ('Q' if wide else 'I'), head, 40 if wide else 32)
    each, count = struct.unpack_from(order + 'HH', head, 58 if wide else 46)
    if not offset or count < 2:
        return False  # it has none
    f.seek(offset)
    table = f.read(each * count)  # less, where the file is cut off
    return any(not table[i * each:(i + 1) * each].strip(b'\0') for i in range(1, count))


def outputs(tree):
    """What ninja's log says it made in the directory `tree`, as paths."""
    try:
        with open(os.path.join(tree, '.ninja_log'), encoding='utf-8', errors='replace') as f:
            return {os.path.normpath(os.path.join(tree, fields[3]))
                    for fields in (line.split('\t') for line in f) if len(fields) > 4}
    except OSError:
        return set()


def look(build):
    """([(path, why, the ninja folder that it is in or None, whether it is a product)], how many
    files were looked at)."""
    found, looked, trees = [], 0, {}
    for at, dirs, files in os.walk(build):
        dirs[:] = [d for d in dirs if not d.endswith('corpus')]
        tree = trees.get(os.path.dirname(at))
        if tree is None and at != build and any(name in files for name in TREE):
            tree = at, outputs(at)
        trees[at] = tree
        for name in files:
            path = os.path.join(at, name)
            mode = os.lstat(path).st_mode if os.path.lexists(path) else 0
            if not stat.S_ISREG(mode):
                continue
            product = bool(PRODUCT.search(name)) or bool(mode & 0o111)
            if product or tree and path in tree[1]:
                looked += 1
                why = torn(path, product)
                if why:
                    found.append((path, why, tree and tree[0], product))
    return found, looked


def delete(found):
    """Deletes those of `found` that are in a folder of ninja's; how many are left."""
    for path, _, tree, product in found:
        if tree and torn(path, product):  # asked again: a build may have made it anew since
            os.unlink(path)
    return sum(1 for f in found if not f[2])


def checkout(root, deleting):
    """What the exit status says of the checkout at `root`."""
    build = os.path.join(root, 'build')
    if os.path.islink(build) or not os.path.isdir(build):
        print('%s: %s' % (build, 'is a link, which is not followed' if os.path.islink(build)
                          else 'there is none'))
        return 2 if os.path.islink(build) else 0
    found, looked = look(build)
    for path, why, _, _ in found:
        size = os.lstat(path).st_size if os.path.lexists(path) else 0
        print('%s %s (%s bytes)' % (os.path.relpath(path, root), why, format(size, ',')))
    print('%s: %d of %d files are half written' % (build, len(found), looked))
    if not found:
        return 0
    if not deleting:
        print('--delete deletes those that ninja made: the next build makes them again')
        return 1
    users = in_use.users(build, programs_only=True)
    if users:
        print('[REFUSED] nothing was deleted, for a file that is being written looks the same: '
              + '; '.join(users[:5]))
        return 2
    left = delete(found)
    print('deleted %d%s' % (len(found) - left, '; %d are outside a folder that ninja builds in: '
                            'delete them yourself' % left if left else ''))
    for tree in sorted({t for p, _, t, _ in found
                        if t and CONFIGURATION.search(os.path.basename(p))}):
        print('its configuration lost a file, so configure it again: ' +
              os.path.relpath(tree, root))
    return 1 if left else 0


def main(argv=None, root=os.path.dirname(TOOLS)):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--delete', action='store_true')
    ap.add_argument('roots', nargs='*', metavar='DIR')
    a = ap.parse_args(argv)
    roots = [os.path.realpath(d) for d in a.roots or [root]]
    for d in roots:
        if not os.path.exists(os.path.join(d, '.git')):
            ap.error('%s is no checkout' % d)
    return max(checkout(d, a.delete) for d in roots)


if __name__ == '__main__':
    sys.exit(main())
