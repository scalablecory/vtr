#!/usr/bin/env python3
"""A Windows 11 in a virtual machine, for the first experiment of decision 0254: does Windows load
our audio effect, from which form of installation, and does the removal leave nothing?

    winvm.py --home FOLDER [--images FOLDER] COMMAND

    prove             show what can be shown without a Windows (a minute)
    check             whether all that `run` needs is there
    run --iso FILE    do the whole experiment, or go on where it stopped
    report            what was found so far
    delete            remove the machine

--home holds the machine's small files, and needs a file system of Linux; its path must be
short. --images, else the same, holds the disk, which may take 80 GB. The machine has no network
and no window, and nothing is installed on this computer. tools/winvm/README.md says more.
"""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import experiment  # noqa: E402
import machine  # noqa: E402
import proof  # noqa: E402
import sound  # noqa: E402
import stick  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
BUILT = ROOT / 'build/windows-clang'
KITS = Path('/mnt/c/Program Files (x86)/Windows Kits/10/bin')
TARGETS = 'quieter_effect,vendor_effect,contour_effect,contour'


def files():
    """The SDK's tools, the newest, and what the preset windows-clang built."""
    kits = sorted(KITS.glob('10.*/x64/signtool.exe'),
                  key=lambda path: [int(part) for part in path.parts[-3].split('.')])
    built = BUILT / 'tests/windows/contour-windows'
    return experiment.Files(kits[-1].parent if kits else KITS, built, built / 'contour.exe')


def missing(home, images, iso=None):
    """What `run` needs and does not find: a list of sentences."""
    wrong = [f'not there: {path}' for path in files().missing()]
    if any(str(BUILT) in line for line in wrong):
        wrong.append(f'build it with: tools/check.py build -p windows-clang {TARGETS}')
    for path in (machine.FIRMWARE, machine.VARS_SECURE, machine.VARS_OPEN,
                 machine.QEMU / 'qemu-system-x86_64', Path('/dev/kvm'), images):
        if not path.exists():
            wrong.append(f'not there: {path}')
    if not stick.available():
        wrong.append('not there: mtools')
    # A socket's address has 108 bytes, with the zero at its end.
    if len(str(home / 'proof/qtest.sock').encode()) > 107:
        wrong.append(f'the path is too long for a socket: {home}')
    if iso is not None:
        wrong += wrong_disc(iso)
    return wrong


def wrong_disc(iso):
    """A disc has 'CD001' (ISO 9660) or 'BEA01' (UDF) in its 17th sector of 2048 bytes."""
    if not iso.is_file():
        return [f'not there: {iso}']
    with open(iso, 'rb') as file:
        file.seek(16 * 2048 + 1)
        name = file.read(5)
    return [] if name in (b'CD001', b'BEA01') else [f'not the image of a disc: {iso}']


def parse(argv):
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--home', type=Path, required=True)
    parser.add_argument('--images', type=Path)
    commands = parser.add_subparsers(dest='command', required=True)
    for name in ('prove', 'check', 'report', 'delete'):
        commands.add_parser(name)
    commands.add_parser('run').add_argument('--iso', type=Path, required=True)
    args = parser.parse_args(argv)
    args.home = args.home.absolute()
    args.images = (args.images or args.home).absolute()
    return args


def main(argv=None):
    args = parse(argv)
    vm = machine.Machine(args.home, args.images)
    try:
        if args.command in ('prove', 'check', 'run'):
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
                its = experiment.Experiment(vm, files())
                if args.command == 'run':
                    print(its.run(args.iso))
                else:
                    print(experiment.report(its.results))
    except (machine.Stopped, stick.Unreadable, sound.NoSound) as why:
        print(f'winvm: {why}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
