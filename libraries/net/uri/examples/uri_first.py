#!/usr/bin/env python3
"""Runs uri_first (the command given) on the links of a mail. Then, without a word unless it goes
wrong: a file from Windows, and a link that is longer than a terminal's line."""
import pathlib
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from example_wav import folder, show  # noqa: E402

LINKS = """\
https://www.mybank.example@login.example/account
http://[2001:db8::7]:8080/status
/news/today.html
mailto:ann@example.com
https:/login.example/account
localhost:8080/status
https://example.com/my report.pdf
https://ann:secret@example.com/100%
"""
LONG = 'https://www.mybank.example:' + 4200 * '1' + '@evil.example/'


def answer(links):
    done = subprocess.run(sys.argv[1:], input=links.encode(), stdout=subprocess.PIPE, check=False)
    return done.returncode, done.stdout.decode().splitlines()


with folder():
    pathlib.Path('links.txt').write_text(LINKS, encoding='utf-8', newline='\n')
    if show('./uri_first < links.txt') != 1:
        sys.exit('two of them are no addresses, and its status does not say so')
if answer('http://a.example/\r\n\r\n') != (0, ['http://a.example/ goes to a.example']):
    sys.exit('it does not take a file from Windows')
# A Windows program that WSL starts writes into a pipe of WSL's, whatever is behind it.
if pathlib.Path('/dev/full').exists() and not sys.argv[1].endswith('.exe'):
    for count in 1, 100_000:
        with open('/dev/full', 'wb') as full:
            if subprocess.run(sys.argv[1:], input=count * b'http://a.example/\n', stdout=full,
                              stderr=subprocess.DEVNULL, check=False).returncode != 1:
                sys.exit('it lost %d answers and did not say so' % count)
# What a program gets when somebody pastes the long one: the terminal cuts it.
for link in LONG, LONG[:4095]:
    if answer(link + '\n') != (1, ['too long to tell where it goes']):
        sys.exit('it says something about a link that may be cut')
