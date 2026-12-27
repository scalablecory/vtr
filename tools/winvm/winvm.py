#!/usr/bin/env python3
"""A Windows 11 in a virtual machine, for the first experiment of decision 0254: does Windows load
our audio effect, from which form of installation, and does the removal leave nothing?

    winvm.py --home FOLDER [--images FOLDER] COMMAND

    prove             show what can be shown without a Windows (a minute)
    check             whether all that `run` needs is there
    run --iso FILE    do the whole experiment, or go on where it stopped. --again PART...:
                      do these again; `report` has their names, before each colon
    ask SCRIPT.ps1... run scripts of ours in the machine, one start each, and print what they
                      say. --from base (as before any effect), fresh, or last (as it was left);
                      --with FILE...: these are in $Stick\\ask too
    link TARGET...    link programs of the preset windows-clang for the machine alone, where they
                      may listen beyond loopback, into FOLDER/programs; `ask --with` takes them
    report            what was found so far
    delete            remove the machine

--home holds the machine's small files, and needs a file system of Linux; its path must be
short. --images, else the same, holds the disk, which may take 80 GB. The machine has no network
and no window, and nothing is installed on this computer. tools/winvm/README.md says more.
"""
import argparse
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import answer  # noqa: E402
import disc  # noqa: E402
import experiment  # noqa: E402
import for_machine  # noqa: E402
import installer  # noqa: E402
import machine  # noqa: E402
import proof  # noqa: E402
import sound  # noqa: E402
import stick  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
BUILT = ROOT / 'build/windows-clang'
KITS = Path('/mnt/c/Program Files (x86)/Windows Kits/10/bin')
TARGETS = 'quieter_effect,vendor_effect,contour_effect,contour,cut_off,plant'


def files():
    """The SDK's tools, the newest, and what the preset windows-clang built."""
    kits = sorted(KITS.glob('10.*/x64/signtool.exe'),
                  key=lambda path: [int(part) for part in path.parts[-3].split('.')])
    built = BUILT / 'vtr/contour-windows'
    return experiment.Files(kits[-1].parent if kits else KITS, built, built / 'contour.exe')


def missing(home, images, iso=None):
    """What `run` needs and does not find: a list of sentences."""
    wrong = [f'not there: {path}' for path in files().missing()]
    if any(str(BUILT) in line for line in wrong):
        wrong.append(f'build it with: tools/check.py build -p windows-clang {TARGETS}')
    for path in (machine.FIRMWARE, machine.VARS_SECURE, machine.VARS_OPEN,
                 Path(machine.qemu_binary('qemu-system-x86_64')), Path('/dev/kvm'), images):
        if not path.exists():
            wrong.append(f'not there: {path}')
    if not stick.available():
        wrong.append('not there: mtools')
    # A socket's address has 108 bytes, with the zero at its end.
    if len(str(home / 'proof/qtest.sock').encode()) > 107:
        wrong.append(f'the path is too long for a socket: {home}')
    if iso is not None:
        wrong += disc.wrong(iso)
    return wrong


def parse(argv):
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--home', type=Path, required=True)
    parser.add_argument('--images', type=Path)
    commands = parser.add_subparsers(dest='command', required=True)
    for name in ('prove', 'check', 'report', 'delete'):
        commands.add_parser(name)
    run = commands.add_parser('run')
    run.add_argument('--iso', type=Path, required=True)
    run.add_argument('--again', nargs='+', default=[], metavar='PART')
    run.add_argument('--only', nargs='+', metavar='PART', choices=installer.PARTS)
    commands.add_parser('link').add_argument('targets', nargs='+', metavar='TARGET')
    asks = commands.add_parser('ask')
    asks.add_argument('scripts', nargs='+', type=Path, metavar='SCRIPT.ps1')
    asks.add_argument('--from', dest='snapshot', default='base',
                      choices=('base', 'fresh', 'last'))
    asks.add_argument('--with', dest='beside', nargs='+', type=Path, default=[], metavar='FILE')
    args = parser.parse_args(argv)
    args.home = args.home.absolute()
    args.images = (args.images or args.home).absolute()
    return args


def ask(its, args):
    """Each script is one start, on what the start before it left."""
    snapshot = None if args.snapshot == 'last' else args.snapshot
    for script in args.scripts:
        said, drop, out = its.ask(script, snapshot, args.beside)
        snapshot = None
        print(f'--- {script.name}, {out}'
              + (f', the soft tone {drop} dB down' if drop is not None else ''))
        print(re.sub(r'[^\x20-\x7e\n]', '?', said))


def link(home, targets):
    """Builds each program as it is, then links it for the machine. Starts nothing."""
    import check
    try:
        for_machine.folder(home)  # refused before a build
        if not check.build('windows-clang', targets):
            return 1
        for target in targets:
            made = for_machine.link(home, BUILT, target, answer.COMPUTER)
            print(f'[ok] {target}, without the guard against listening beyond loopback, for the '
                  f'machine alone: {made}')
    except for_machine.Refused as why:
        print(f'winvm: {why}', file=sys.stderr)
        return 1
    return 0


def main(argv=None):
    args = parse(argv)
    if args.command == 'link':
        return link(args.home, args.targets)
    vm = machine.Machine(args.home, args.images)
    try:
        if args.command in ('prove', 'check', 'run', 'ask'):
            wrong = missing(args.home, args.images, getattr(args, 'iso', None))
            if wrong:
                raise machine.Stopped('\n'.join(wrong))
        if args.command == 'prove':
            return 1 if proof.prove(args.home, args.images) else 0
        if args.command == 'check':
            vm.check_room()
            print('all is there')
        elif args.command == 'delete':
            with vm.alone():
                vm.delete()
                (args.home / 'results.json').unlink(missing_ok=True)
        else:
            with vm.alone():
                here = files()
                if args.command != 'report':
                    here = here.kept(args.home / 'built')
                its = experiment.Experiment(vm, here)
                if args.command == 'ask':
                    ask(its, args)
                    return 0
                if args.command == 'run':
                    its.forget(*args.again)
                    its.run(args.iso)
                    installer.run(its, args.only)
                print(experiment.report(its.results))
                print(installer.report(its.results))
    except (machine.Stopped, stick.Unreadable, sound.NoSound) as why:
        print(f'winvm: {why}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
