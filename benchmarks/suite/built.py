"""Whether a server of the shop was built from the sources that are there now.

A mutation run leaves a server with a planted fault behind, and somebody forgets to build again:
both would be tested, or measured, as the server. So servers/build.py notes beside each program
what it was made from, and who starts one asks why_not() first.

Usage: built.py PROGRAM   (as the load tool asks: it prints why not, and ends with 1; else with 0)
"""
import hashlib
import json
import os
import sys

SERVERS = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'servers')


def sources(server, servers=SERVERS):
    """The hash of all files of a server, their names, and the script that builds it."""
    files = [os.path.join(servers, 'build.py')]
    for folder, folders, names in os.walk(os.path.join(servers, server)):
        folders.sort()
        files += [os.path.join(folder, name) for name in sorted(names)]
    whole = hashlib.sha256()
    for name in files:
        with open(name, 'rb') as f:
            content = f.read()
        whole.update(b'%s\0%d\0' % (os.path.relpath(name, servers).encode(), len(content)))
        whole.update(content)
    return whole.hexdigest()


def note(program, server, made_from):
    """`made_from` is sources() from before the build: what changes meanwhile is not in it."""
    with open(program + '.sources', 'w', encoding='utf-8') as f:
        json.dump({'server': server, 'sources': made_from}, f)


def forget(program):
    """Before a build, so that one that fails leaves no program that passes for a new one."""
    for name in (program + '.sources', program):
        if os.path.exists(name):
            os.remove(name)


def why_not(program, servers=SERVERS):
    """Why the program must not be taken for the server of this tree, or None."""
    try:
        with open(program + '.sources', encoding='utf-8') as f:
            noted = json.load(f)
    except FileNotFoundError:
        return 'nothing says from which sources %s was built' % program
    if noted['sources'] == sources(noted['server'], servers):
        return None
    return '%s was not built from the sources that are there now: build it again' % program


def main():
    if len(sys.argv) != 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    why = why_not(sys.argv[1])
    if why:
        print(why)
    return 1 if why else 0


if __name__ == '__main__':
    sys.exit(main())
