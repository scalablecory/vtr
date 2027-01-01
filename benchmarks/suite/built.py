"""Whether a server of the shop was built from the sources that are there now.

A mutation run leaves a server with a planted fault behind, and somebody forgets to build again:
both would be tested, or measured, as the server. So servers/build.py notes beside each program
what it was made from, and who starts one asks why_not() first. Of vtr's own, which CMake builds,
ninja knows it: not_built().

Usage: built.py PROGRAM   (as the load tool asks: it prints why not, and ends with 1; else with 0)
       built.py --note PROGRAM COMPILER   (as the load tool's build does, for its results)
"""
import glob
import hashlib
import json
import os
import re
import subprocess
import sys

import installed

SERVERS = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'servers')
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(SERVERS)))
# Windows' own, as servers/build.py finds them.
DOTNET = '/mnt/c/Program Files/dotnet/shared'
RUST = '/mnt/c/Users/*/.rustup/toolchains/*-x86_64-pc-windows-msvc/bin/rustc.exe'


def sources(server, servers=SERVERS):
    """The hash of all files of a server, their names, and the script that builds it. Lines may end
    as Windows ends them: its .NET writes a lock file again that way, which git calls the same."""
    files = [os.path.join(servers, 'build.py')]
    for folder, folders, names in os.walk(os.path.join(servers, server)):
        folders.sort()
        files += [os.path.join(folder, name) for name in sorted(names)]
    whole = hashlib.sha256()
    for name in files:
        with open(name, 'rb') as f:
            content = f.read().replace(b'\r\n', b'\n')
        whole.update(b'%s\0%d\0' % (os.path.relpath(name, servers).encode(), len(content)))
        whole.update(content)
    return whole.hexdigest()


def checked_out():
    """The commit that is there, and whether files of it have been changed since."""
    def git(*words):
        return subprocess.run(['git', '-C', SERVERS, *words], check=True, capture_output=True,
                              text=True).stdout.strip()
    try:
        return {'commit': git('rev-parse', 'HEAD'),
                'changed': bool(git('status', '--porcelain', '--untracked-files=no'))}
    except (OSError, subprocess.CalledProcessError):
        return {}  # a copy without its history


def compilers(program):
    """What made it, as far as the program or what lies beside it says: .NET compiles while it
    runs, so there it is the runtime."""
    config = os.path.splitext(program)[0] + '.runtimeconfig.json'
    if os.path.exists(config):
        with open(config, encoding='utf-8-sig') as f:
            told = json.load(f)['runtimeOptions']
        return ['%s %s' % (each['name'], each['version'])
                for each in told.get('includedFrameworks') or ()] or [
                    taken(each['name'], each['version'])
                    for each in told.get('frameworks') or
                    [told[key] for key in ('framework',) if key in told]]
    with open(program, 'rb') as f:
        its = f.read()
    # One of them stands in brackets of its own.
    found = set(re.findall(rb'rustc version [!-~]+(?: \([ -\'*-~]+\))?', its))
    commits = set(re.findall(rb'/rustc/([0-9a-f]{40})/', its))
    return sorted(each.decode() for each in found) or [
        of_commit(each.decode()) for each in sorted(commits)]


def taken(name, least, there=DOTNET):
    """The runtime that .NET takes for a program which brings none and names the least that it
    needs: the latest patch of the same version that is there."""
    own, folder = least.rsplit('.', 1)[0] + '.', os.path.join(there, name)
    found = [int(each.removeprefix(own)) for each in
             (os.listdir(folder) if os.path.isdir(folder) else ())
             if each.removeprefix(own).isdecimal()]
    return '%s %s' % (name, own + str(max(found)) if found else least + ' or a later patch')


def of_commit(commit, rust=RUST):
    """The compiler of a program of Windows, which has no more of it than this commit. When it is
    not the version of the program for Linux, that is said too."""
    said = 'rustc of the commit ' + commit[:9]
    for each in glob.glob(rust):
        version = subprocess.run([each, '--version'], stdin=subprocess.DEVNULL, text=True,
                                 capture_output=True, check=False).stdout.strip()
        its = re.fullmatch(r'rustc (\S+) \(([0-9a-f]+) .*\)', version)
        if its and commit.startswith(its.group(2)):
            said = version.replace('rustc', 'rustc version', 1)
            if its.group(1) == installed.RUST:
                return said
    return '%s, while the program for Linux is compiled by %s' % (said, installed.RUST)


def note(program, server, made_from, *more):
    """`made_from` is sources() from before the build: what changes meanwhile is not in it. The
    rest is for a result (load/result.hpp, origin: change both), with `more` that it runs with."""
    with open(program + '.sources', 'w', encoding='utf-8') as f:
        json.dump({'server': server, 'sources': made_from, **checked_out(),
                   'compilers': [*compilers(program), *more]}, f)


def note_tool(program, compiler):
    """The same of the load tool, whose build knows its compiler and calls this."""
    with open(program + '.sources', 'w', encoding='utf-8') as f:
        json.dump({**checked_out(), 'compilers': [' '.join(compiler.split())]}, f)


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


def in_tree(program, root=ROOT):
    """The name below `root` of a program that vtr's own build makes there, build/PRESET/...; None:
    it is another's."""
    its = os.path.relpath(os.path.abspath(program), root)
    parts = its.split(os.sep)
    return its if len(parts) > 2 and parts[0] == 'build' and os.path.exists(
        os.path.join(root, *parts[:2], 'build.ninja')) else None


def not_built(program, root=ROOT):
    """Why such a program (in_tree()) is not of the sources that are there; empty: it is."""
    tree = '/'.join(program.split('/')[:2])  # build/PRESET
    how = 'tools/check.py build -p %s %s' % (
        os.path.basename(tree), os.path.splitext(os.path.basename(program))[0])
    if not os.path.exists(os.path.join(root, program)):
        return '%s is not there: %s' % (program, how)
    # Linking an image's .elf makes its .img too, and ninja does not know that name. Where a CMake
    # file changed, ninja speaks of that alone, and not of `no work`.
    known, end = os.path.splitext(os.path.relpath(program, tree))
    said = subprocess.run(['ninja', '-C', os.path.join(root, tree), '-n',
                           known + {'.img': '.elf'}.get(end, end)],
                          capture_output=True, text=True, check=False)
    return '' if 'no work to do' in said.stdout else (
        '%s is not of the sources that are there now: %s' % (program, how))


def environment(program, servers=SERVERS):
    """What the program has to find in its environment, as a file beside its sources says."""
    try:
        with open(program + '.sources', encoding='utf-8') as f:
            folder = json.load(f).get('server', '')
        with open(os.path.join(servers, folder, 'environment.json'), encoding='utf-8') as f:
            return json.load(f)
    except FileNotFoundError:
        return {}  # no server of ours, or one that needs nothing


def main():
    if len(sys.argv) == 4 and sys.argv[1] == '--note':
        note_tool(sys.argv[2], sys.argv[3])
        return 0
    if len(sys.argv) != 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    why = why_not(sys.argv[1])
    if why:
        print(why)
    return 1 if why else 0


if __name__ == '__main__':
    sys.exit(main())
