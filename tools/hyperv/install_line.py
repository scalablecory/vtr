#!/usr/bin/env python3
"""Prints the one line that installs the runners, with nothing to fill in.

  install_line.py [--remove]

The line is for a PowerShell window of the user who will run images. Windows asks once whether the
change is wanted; then a second window installs, says what it did, and stays open until Enter.
--remove prints the line that takes everything out again.

This copies install.ps1 and the runners of this checkout to %LOCALAPPDATA%\\vtr-install, since a
program with an administrator's rights does not see WSL's files. The line has the sha256 of all,
so what runs with those rights is what was here when the line was made, whatever became of the
copies.
"""
import argparse
import hashlib
import pathlib
import shutil
import subprocess
import sys

import hv_run

HERE = pathlib.Path(__file__).resolve().parent
POWERSHELL = r'C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe'
WHO = ('[Console]::OutputEncoding=[Text.Encoding]::UTF8;'
       '[Security.Principal.WindowsIdentity]::GetCurrent().Name;'
       "[Environment]::GetFolderPath('LocalApplicationData')")
# The installer's word for the hash of each runner, the name of its copy, and the runner.
RUNNERS = (('-HyperV', 'runner.ps1', HERE / 'runner.ps1'),
           ('-Counters', 'counters-runner.ps1', HERE.parent / 'perf/counters/runner.ps1'))
# First of all where modules come from, since the user's settings say so too. The bytes that were
# compared are the ones that run. The window waits for Enter by itself: with -NoExit PowerShell
# would load what the user has for typing in it.
INSTALL = ("$env:PSModulePath=[Environment]::SystemDirectory+'\\WindowsPowerShell\\v1.0\\Modules'; "
           "try {$b=[IO.File]::ReadAllBytes('%(folder)s\\install.ps1'); "
           "if (([BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($b))"
           " -replace '-') -ne '%(installer)s') {throw 'install.ps1 has been changed'}; "
           "& ([scriptblock]::Create([Text.Encoding]::UTF8.GetString($b))) %(words)s} "
           "catch {[Console]::WriteLine('FAILED: '+$_.Exception.Message)}; "
           "[Console]::WriteLine('Enter closes this window.'); [void][Console]::ReadLine()")


class Cannot(Exception):
    """The text is for a person."""


def quoted(text):
    """Inside '...' of PowerShell. A " would end the words of a program's command line, and the
    others end a '...' as a ' does."""
    if any(mark in text for mark in '"\u2018\u2019\u201a\u201b'):
        raise Cannot('a quotation mark in %s' % text)
    return text.replace("'", "''")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def line_for(folder, user, remove=False):
    """`folder` has the copies; it and `user` as Windows has them."""
    words = ' '.join(["-From '%s' -User '%s'" % (quoted(folder), quoted(user))] +
                     ['%s %s' % (word, digest(runner)) for word, _, runner in RUNNERS] +
                     ['-Remove'] * remove)
    inner = INSTALL % {'folder': quoted(folder), 'installer': digest(HERE / 'install.ps1'),
                       'words': words}
    return ("Start-Process %s '-NoProfile -NonInteractive -ExecutionPolicy Bypass"
            " -Command \"%s\"' -Verb RunAs" % (POWERSHELL, quoted(inner)))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--remove', action='store_true')
    said = parser.parse_args(argv)
    user, home = subprocess.run(
        [hv_run.wsl_path(POWERSHELL), '-NoProfile', '-NonInteractive', '-Command', WHO],
        stdin=subprocess.DEVNULL, capture_output=True, text=True, check=True).stdout.splitlines()
    folder = home + '\\vtr-install'
    here = hv_run.wsl_path(folder)
    here.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(HERE / 'install.ps1', here / 'install.ps1')
    for _, name, runner in RUNNERS:
        shutil.copyfile(runner, here / name)
    print(line_for(folder, user, said.remove))


if __name__ == '__main__':
    try:
        main()
    except Cannot as why:
        sys.exit('install_line: %s' % why)
