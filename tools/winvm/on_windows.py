#!/usr/bin/env python3
"""What this computer's Windows can say of the files for the virtual machine, without installing,
registering or signing anything and without administrator rights.

    on_windows.py FOLDER     an empty folder on a drive of the PC; it stays, to be looked at

    the INF files     read by Windows' own reader (inf_read.cpp), and compared with what was meant
    the catalogues    made by the SDK's makecat, which reads our lists and writes a file each
    the scripts       parsed by Windows PowerShell, and the C# in them compiled; nothing is run
"""
from pathlib import Path
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent / 'hyperv')]
import infs  # noqa: E402
from relay import newest  # noqa: E402
import winvm  # noqa: E402

POWERSHELL = '/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe'
CARD = infs.Card('HDAUDIO\\FUNC_01&VEN_1AF4&DEV_0012', ('eLineOutTopo', 'eLineOutWave'))
PARSE = r"""
$bad = 0
foreach ($file in 'agent.ps1', 'job.ps1', 'installer.ps1') {
  $errors = $null
  $tree = [Management.Automation.Language.Parser]::ParseFile("$($PWD.ProviderPath)\$file",
    [ref]$null, [ref]$errors)
  foreach ($one in $errors) { "${file}: $($one.Extent.StartLineNumber): $($one.Message)"; $bad++ }
  foreach ($text in $tree.FindAll({ $args[0] -is
      [Management.Automation.Language.StringConstantExpressionAst] -and
      $args[0].Value -match '^using System;' }, $true)) {
    try { Add-Type $text.Value; "${file}: its C# compiles" } catch { "${file}: $_"; $bad++ }
  }
}
exit $bad
"""


def windows(path):
    return subprocess.run(['wslpath', '-w', path], capture_output=True, text=True,
                          check=True).stdout.strip()


def build(folder):
    """inf_read.cpp's program, as tools/hyperv/relay.py builds its own."""
    tools = newest('/mnt/c/Program Files*/Microsoft Visual Studio/*/*/VC/Tools/MSVC/*')
    kit = newest('/mnt/c/Program Files*/Windows Kits/10')
    program = folder / 'inf_read.exe'
    subprocess.run(
        ['clang++-20', '--target=x86_64-pc-windows-msvc', '-Xmicrosoft-visualc-tools-root', tools,
         '-Xmicrosoft-windows-sdk-root', kit,
         '-Xmicrosoft-windows-sdk-version', Path(newest(kit + '/Lib/10.*')).name,
         '-fms-compatibility-version=19.' + Path(tools).name.split('.')[1],
         '-std=c++23', '-O2', '-Wall', '-Wextra', '-Werror', '-fms-runtime-lib=static',
         '-fuse-ld=lld', HERE / 'inf_read.cpp', '-o', program, '-lsetupapi'], check=True)
    return program


def packages():
    """(folder's name, effect, its files) for every form, and for a DLL outside its package."""
    for effect in (infs.QUIETER, infs.VENDOR, infs.CONTOUR):
        for form in infs.FORMS:
            card = CARD if form == 'card' else None
            yield f'{effect.word}-{form}', effect, infs.package(effect, form, card)
            yield f'{effect.word}-{form}-outside', effect, infs.package(effect, form, card, True)


def unquoted(line):
    """The fields of one of our own lines, as Windows' reader gives them."""
    fields, field, inside = [], '', False
    for letter in line:
        if letter == '"':
            inside = not inside
        elif letter == ',' and not inside:
            fields.append(field.strip())
            field = ''
        else:
            field += letter
    return [*fields, field.strip()]


def misread(text, said):
    """The registry lines of an INF that Windows' reader did not give back field by field."""
    read = set(said.splitlines())
    strings = {'%13%': '', '%16422%': ''}  # folders: only the rest is compared
    wrong = []
    for line in text.splitlines():
        if line.startswith('HKR,'):
            tail = '|'.join(unquoted(line))
            for name in strings:
                tail = tail.split(name)[-1]
            if not any(each.endswith(tail) for each in read):
                wrong.append(line)
    return wrong


def main(argv):
    if len(argv) != 1:
        sys.exit(__doc__)
    folder = Path(argv[0]).absolute()
    if folder.exists() and any(folder.iterdir()):
        sys.exit(f'on_windows: not empty: {folder}')
    folder.mkdir(exist_ok=True)
    reader, files, bad = build(folder), winvm.files(), 0
    for name, effect, texts in packages():
        its = folder / name
        its.mkdir()
        for file, text in texts.items():
            (its / file).write_text(text, encoding='ascii', newline='\r\n')
        shutil.copyfile(files.effects / effect.dll, its / effect.dll)
        for file, text in texts.items():
            if file.endswith('.inf'):
                done = subprocess.run([reader, windows(its / file)], capture_output=True)
                said = done.stdout.decode('utf-8', 'replace').replace('\r\n', '\n')
                wrong = misread(text, said)
                fine = done.returncode == 0 and not wrong
                print(f'{name}/{file}:', 'read as meant' if fine else 'WRONG',
                      '' if fine else said.splitlines()[:3] + wrong[:3])
            else:
                done = subprocess.run([files.kit / 'makecat.exe', '-r', '-v', file], cwd=its,
                                      capture_output=True, text=True, errors='replace')
                fine = done.returncode == 0 and (its / file).with_suffix('.cat').is_file()
                print(f'{name}/{file}:', 'its catalogue is made' if fine else done.stdout)
            bad += not fine
    for script in ('agent.ps1', 'job.ps1', 'installer.ps1'):
        shutil.copyfile(HERE / 'guest' / script, folder / script)
    done = subprocess.run([POWERSHELL, '-NoProfile', '-NonInteractive', '-Command', PARSE],
                          cwd=folder, capture_output=True, text=True, errors='replace')
    print('the scripts:', done.stdout.strip() or done.stderr.strip() or 'parsed')
    bad += done.returncode != 0
    print('all fine' if not bad else f'{bad} WRONG')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
