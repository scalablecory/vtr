"""Replay the selected probe's real link, with an unused unresolved reference.

All outputs go to a temporary directory; no image post-link commands are executed.
"""
import json
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile


def run(command, directory):
    return subprocess.run(command, cwd=directory, text=True, capture_output=True, timeout=45)


def main():
    build = Path(sys.argv[1]).resolve()
    commands = subprocess.check_output(
        ['ninja', '-C', str(build), '-t', 'commands', 'freestanding_link_probe.elf'],
        text=True).splitlines()
    # Ninja's executable rule surrounds the link with ':' and post-link commands.
    command = shlex.split(commands[-1].split(' && ')[1])
    entries = json.loads((build / 'compile_commands.json').read_text())
    entry = next(e for e in entries if e['file'].endswith('/freestanding/link_probe.cpp'))
    with tempfile.TemporaryDirectory(prefix='vtr-link-gc-') as temporary:
        path = Path(temporary)
        source, obj = path / 'unused.cpp', path / 'unused.o'
        source.write_text('extern "C" void vtr_missing_for_link_probe();\n'
                          'extern "C" void vtr_unused_link_probe() { '
                          'vtr_missing_for_link_probe(); }\n')
        compile_command = shlex.split(entry['command'])
        compile_command[compile_command.index('-o') + 1] = str(obj)
        compile_command[compile_command.index('-c') + 1] = str(source)
        result = run(compile_command, build)
        assert result.returncode == 0, result.stderr
        command[command.index('-o') + 1] = str(path / 'probe.elf')
        command = [('-Wl,-Map,' + str(path / 'probe.map'))
                   if arg.startswith('-Wl,-Map,') else arg for arg in command]
        # A successful ordinary replay excludes unrelated startup/ABI failures.
        result = run(command, build)
        assert result.returncode == 0, result.stderr
        result = run(command + [str(obj)], build)
        assert result.returncode != 0, 'selected probe discarded the missing reference'
        assert 'vtr_missing_for_link_probe' in result.stderr, result.stderr
        # The old policy drops exactly this unused reference, with the same inputs.
        result = run(command + [str(obj), '-Wl,--gc-sections'], build)
        assert result.returncode == 0, result.stderr
        print('selected no-GC rejects unused missing reference; baseline and GC controls link')


if __name__ == '__main__':
    main()
