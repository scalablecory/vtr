#!/usr/bin/env python3
"""Runs json_first (the command given) on a file of settings, and on the mistakes that people
make in one."""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from example_wav import folder, show  # noqa: E402

with folder():
    for name, members in (('server.json', '  "host": "caf\\u00e9.example",\n  "port": 8080'),
                          ('large.json', '  "host": "example.org",\n  "port": 80800'),
                          ('quotes.json', '  "host": "example.org",\n  "port": "8080"'),
                          ('typo.json', '  "host": "example.org",\n  "prot": 8080'),
                          ('short.json', '  "host": "example.org"')):
        pathlib.Path(name).write_text('{\n' + members + '\n}\n')
        if name == 'server.json':
            print('$ cat server.json\n' + pathlib.Path(name).read_text(), end='', flush=True)
        show('./json_first ' + name)
