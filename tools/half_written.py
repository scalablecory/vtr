#!/usr/bin/env python3
"""After a crash of the machine: what a build had not finished writing to the disk. `ninja` takes
such a file for built, since its name, time and often its size are there.

    tools/half_written.py [DIR...]          names them in the build/ of this checkout, or of each
                                            checkout DIR
    tools/half_written.py --delete [DIR...] deletes them there, and the next build makes them
                                            again; not while a build or a program of it runs

It looks at what ninja's log says is built, and at the files of CMake's configuration, in each
folder of build/ that ninja builds in: an output that the log does not have, ninja makes again by
itself. A boot image or a .pdb that a link makes beside its output, without telling ninja, is looked
at too, and --delete takes that output with it, or ninja would not link again.
Half written is an object, an archive, a program or a file of the configuration that is empty or
begins with zeros, an ELF file whose end is missing or zeros, and any other output that is nothing
but zeros in its first 64 KB. An output of another kind that is empty is left alone: a stamp is so
on purpose, and so are the zeros of a fuzz corpus. A file that cannot be read is named and never
deleted. No link is followed. A file that lost a page in its middle is not found: after such a
crash a program that behaves strangely is still deleted by hand. The compiler cache needs no look:
ccache checks what it reads, takes a broken result for none and writes it anew (4.9.1, tried with
a result that was empty, all zeros, and zeros in its middle, and with a manifest of zeros).

Exit: 0 nothing is (or is left) half written, 1 something is, 2 refused or a usage error.

Tests: tools/tests/test_half_written.py; mutations: tools/tests/half_written_mutations.json."""
import argparse
import os
import re
import stat
import struct
import sys
import typing

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS)
import in_use  # noqa: E402

PRODUCT = re.compile(r'\.(o|obj|a|lib|so(\.\d+)*|d|exe|dll|efi|elf|pcm|gch|pdb|ddi)$')
CONFIGURATION = re.compile(r'(^|/)(build\.ninja|CMakeCache\.txt|cmake_install\.cmake|'
                           r'CTestTestfile\.cmake|CMakeFiles/(.*/)?[^/]*\.(cmake|ninja)|'
                           r'(generated|emulated)/.*)$')
BESIDE = ('.efi', '.img', '.pdb', '.lib')
TREE = ('build.ninja', '.ninja_log', 'CMakeCache.txt')  # one of them marks where ninja builds
HEAD = 16
MUCH = 1 << 16


class Unreadable(Exception):
    """Why a file cannot be looked at."""


def torn(path, product=True):
    """Why the file is half written, or None. Of what is no `product` only zeros count."""
    try:
        if not os.lstat(path).st_size:
            return 'is empty' if product or path.endswith('.img') else None
        with open(path, 'rb', buffering=0) as f:
            head = f.read(64)
            if not head[:HEAD].strip(b'\0'):
                if product or not (head + f.read(MUCH - len(head))).strip(b'\0'):
                    return 'begins with zeros'
            elif product and head[:4] == b'\x7fELF' and end_is_missing(f, head):
                return 'has no end'
    except FileNotFoundError:
        pass  # deleted meanwhile
    except OSError as e:
        raise Unreadable('cannot be read: %s' % e.strerror) from e
    return None


def end_is_missing(f, head):
    """Whether the table of sections, which linkers and assemblers put last, is not all there."""
    wide = head[4:5] == b'\2'
    if len(head) < (64 if wide else 52):
        return True
    order = '<' if head[5] == 1 else '>'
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


class Broken(typing.NamedTuple):
    path: str
    why: str
    tree: str  # the ninja folder that it is in
    product: bool
    configuration: bool  # CMake makes it, not ninja
    of: tuple  # the outputs with which ninja makes it, though its log has them alone


def beside(outputs_):
    """{a file that a linker or a command after it may write: the outputs of that name}."""
    found = {}
    for path in sorted(outputs_):
        for ending in BESIDE:
            found.setdefault(os.path.splitext(path)[0] + ending, []).append(path)
    return {path: tuple(of) for path, of in found.items() if path not in outputs_}


def look(build):
    """([Broken], [(path, why it cannot be looked at)], how many files were looked at)."""
    found, unread, looked, trees = [], [], 0, {}
    for at, dirs, files in os.walk(build, onerror=lambda e: unread.append(
            (e.filename, 'cannot be read: %s' % e.strerror))):
        dirs[:] = [d for d in dirs if not d.endswith('corpus')]
        tree = trees.get(os.path.dirname(at))
        if tree is None and at != build and any(name in files for name in TREE):
            made = outputs(at)
            tree = at, made, beside(made)
        trees[at] = tree
        for path in (os.path.join(at, name) for name in files if tree):
            of = tree[2].get(path, ())
            configuration = path not in tree[1] and not of and bool(
                CONFIGURATION.search(os.path.relpath(path, tree[0])))
            mode = os.lstat(path).st_mode if os.path.lexists(path) else 0
            if stat.S_ISREG(mode) and (configuration or of or path in tree[1]):
                product = bool(configuration or PRODUCT.search(path) or mode & 0o111)
                looked += 1
                try:
                    why = torn(path, product)
                    if why:
                        found.append(Broken(path, why, tree[0], product, configuration, of))
                except Unreadable as e:
                    unread.append((path, str(e)))
    return found, unread, looked


def delete(found):
    """Deletes `found`, and says what it cannot; how many of them are left."""
    left = 0
    for f in found:
        try:
            if torn(f.path, f.product):  # asked again: a build may have made it anew since
                for path in f.of:  # before the file itself, by which the next run finds them
                    if os.path.lexists(path):
                        os.unlink(path)
                os.unlink(f.path)
        except (OSError, Unreadable) as e:
            print('not deleted: %s: %s' % (f.path, e))
            left += 1
    return left


def checkout(root, deleting):
    """What the exit status says of the checkout at `root`."""
    build = os.path.join(root, 'build')
    if os.path.islink(build) or not os.path.isdir(build):
        print('%s: %s' % (build, 'is a link, which is not followed' if os.path.islink(build)
                          else 'there is none'))
        return 2 if os.path.islink(build) else 0
    found, unread, looked = look(build)
    for f in found:
        size = os.lstat(f.path).st_size if os.path.lexists(f.path) else 0
        print('%s %s (%s bytes)%s' % (os.path.relpath(f.path, root), f.why, format(size, ','),
                                      ', made with ' + ', '.join(map(os.path.basename, f.of))
                                      if f.of else ''))
    for path, why in unread:
        print('%s %s' % (os.path.relpath(path, root), why))
    print('%s: %d of %d files are half written%s' % (
        build, len(found), looked, ', %d cannot be read' % len(unread) if unread else ''))
    if not found:
        return 1 if unread else 0
    if not deleting:
        print('--delete deletes them, and what they were made with: the next build makes them '
              'again')
        return 1
    trees = sorted({f.tree for f in found})
    users = [user for tree in trees for user in in_use.users(tree, writers_only=True)]
    if users:
        print('[REFUSED] nothing was deleted, for a file that is being written looks the same: '
              + '; '.join(users[:5]))
        return 2
    left = delete(found)
    print('deleted %d' % (len(found) - left))
    for tree in trees:
        if any(f.tree == tree and f.configuration for f in found):
            print('its configuration lost a file, so configure it again: ' +
                  os.path.relpath(tree, root))
    return 1 if left or unread else 0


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
