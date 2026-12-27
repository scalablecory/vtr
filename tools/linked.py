"""How a preset's build makes one program: the command that links it and those that compile its own
sources, as ninja and the compile database have them. For what makes a program like it in another
place: `probe.py --like` (another source), `frames.py try` (a changed header) and `winvm.py link`
(without a guard). Nothing here writes into the build tree; the caller builds the program first,
so that its libraries are there."""
import json
import os
import re
import shlex
import subprocess

# What a link writes beside the program, each in a word of its own.
BESIDE = re.compile(r'(/implib:|/pdb:|/map:|--dependency-file=|-Map=)(.+)', re.I)


class Unknown(Exception):
    """The build has no such program, or makes it in a way that this cannot repeat."""


def ninja(build_dir, *args):
    p = subprocess.run(['ninja', '-C', build_dir, '-t', *args], capture_output=True, text=True)
    if p.returncode:
        raise Unknown((p.stderr or p.stdout).strip().splitlines()[0])
    return p.stdout


def output_of(build_dir, target):
    """The file that the target's name stands for in build.ninja, from the build directory."""
    name, seen = target, set()
    while True:
        lines = ninja(build_dir, 'query', name).splitlines()
        if '  input: phony' not in lines or name in seen:
            return name
        seen.add(name)
        at = lines.index('  input: phony') + 1
        inputs = []
        while at < len(lines) and lines[at].startswith('    '):
            inputs.append(lines[at].strip())
            at += 1
        inputs = [i for i in inputs if not i.startswith('|')]  # `| file`: not what it is made of
        if len(inputs) != 1:
            raise Unknown('%s is a group of targets, not one program' % target)
        name = inputs[0]


class Program:
    """`output` is the program, and `sources` the units of the compile database that are its own,
    in the order in which it links them: the first is the one that CMake names first."""

    def __init__(self, build_dir, target):
        self.dir, self.target = build_dir, target
        self.output = output_of(build_dir, target)
        text = ninja(build_dir, 'commands', '-s', self.output)
        self.words = self.link_words(text)
        with open(os.path.join(build_dir, 'compile_commands.json'), encoding='utf-8') as f:
            units = {self.name(u): u for u in json.load(f) if u.get('output')}
        self.objects = [w for w in self.words if w in units and
                        '/CMakeFiles/%s.dir/' % target in '/' + w]
        self.sources = [units[o] for o in self.objects]
        self.units = units
        if not self.sources:
            raise Unknown('%s has no source of its own' % target)

    def name(self, unit):
        return os.path.relpath(os.path.join(unit['directory'], unit['output']), self.dir)

    def link_words(self, text):
        """The words of the one command among those of its build step that writes the program."""
        for command in split(shlex.split(text), '&&'):
            if '-o' in command[:-1] and command[command.index('-o') + 1] == self.output:
                if any(w.startswith('@') for w in command):
                    raise Unknown('%s is linked by a response file' % self.target)
                return command
        raise Unknown('%s is not linked by a compiler' % self.target)

    def every_object(self):
        """Its own objects, and those in the build's libraries that it links."""
        found = list(self.objects)
        libraries = {w for w in self.words if w.endswith(('.a', '.lib')) and not w.startswith('/')
                     and os.path.isfile(os.path.join(self.dir, w))}
        for text in ninja(self.dir, 'query', *sorted(libraries)).split('  input: ')[1:] \
                if libraries else ():
            inputs = text.split('  outputs:')[0].splitlines()[1:]
            found += [i.strip() for i in inputs if i.strip() in self.units]
        return list(dict.fromkeys(found))

    def with_file(self, path):
        """Those of every_object that the compiler read the file `path` for."""
        out, now, path = [], None, os.path.realpath(path)
        for line in ninja(self.dir, 'deps', *self.every_object()).splitlines():
            if not line.startswith(' '):
                now = line.partition(': #deps')[0]
            elif os.path.realpath(os.path.join(self.dir, line.strip())) == path:
                out.append(now)
        return out

    def compile(self, unit):
        """The command that compiles `unit`, to run in its `directory`, without the source, its
        outputs and `-c`."""
        from mutate import compile as compiling
        words = compiling.syntax_command(unit)
        at = words.index('-o')
        del words[at:at + 2]
        there = os.path.normpath(os.path.join(unit['directory'], unit['file']))
        return [w for w in words if w != '-c' and
                os.path.normpath(os.path.join(unit['directory'], w)) != there]

    def link(self, output, objects):
        """The command that links `output`, an absolute path, to run in the build directory.
        `objects`: {one of the program's own objects: the file in its place, or None for none}.
        What a link writes beside the program goes beside `output`."""
        out = []
        for word in self.words:
            beside = BESIDE.fullmatch(word)
            if word in objects:
                out += [objects[word]] if objects[word] else []
            elif word == self.output:
                out.append(output)
            elif beside:
                out.append(beside.group(1) + output + '.' + os.path.basename(beside.group(2)))
            elif self.output in word:
                raise Unknown('%s: the link writes %s, which would replace the build\'s own' % (
                    self.target, word))
            else:
                out.append(word)
        return out


def split(words, at):
    out = [[]]
    for w in words:
        if w == at:
            out.append([])
        else:
            out[-1].append(w)
    return out
