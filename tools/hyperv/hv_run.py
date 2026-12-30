#!/usr/bin/env python3
"""Boot a VHDX in one of the runner's Hyper-V VMs from WSL, and print what its console said.

The elevated half is runner.ps1, installed once by install.ps1 (tools/hyperv/README.md).
This half copies the image to the runner's inbox, writes the request, starts the scheduled
task and waits for its result. The runner's config.json says where its inbox is.

usage: hv_run.py IMAGE.vhdx [--seconds N] [--until TEXT]... [--expect TEXT]... [--network]
                 [--memory MB] [--cores N] [--event SECONDS:ACTION]... [--console-closed]
                 [--screens FOLDER] [--machine NAME] [--runner FOLDER]
       hv_run.py --check [--machine NAME] [--runner FOLDER]
--machine is vtr-test, or vtr-databases, which can run beside it.
--check starts no VM: the runner only says whether it could.
--screens writes the pictures that the action screenshot took to FOLDER, as PNG files.

One run at a time has the machine of a name, whichever checkout it is from. The next one says since
when it is in use, and gives up after two minutes.

Exit status: 0 if the run ended as it should, every --expect was said and the bytes of every
picture were understood; 3 if the machine was in use; else 1. A signal that ends it (TERM, HUP, INT)
gives 128 and its number, and the image is taken out of the inbox first. A VM that runs by then goes
on until its own end or its time.
"""
import argparse
import fcntl
import json
import os
import pathlib
import re
import shutil
import signal
import struct
import subprocess
import sys
import time
import zlib

# Each machine's folder and task, as install.ps1's $copies has them.
MACHINES = {
    'vtr-test': (pathlib.Path('/mnt/c/Program Files/vtr-hyperv'), r'\vtr\hyperv-runner'),
    'vtr-databases': (pathlib.Path('/mnt/c/Program Files/vtr-hyperv-databases'),
                      r'\vtr\hyperv-databases')}
SCHTASKS = '/mnt/c/Windows/System32/schtasks.exe'
RUN_MARGIN_S = 90  # to make the VM, and to delete it
BEGINS_S = 30  # the runner makes the run's folder first; Windows ignores a start beside another run
LOCKS = '/tmp'  # one folder for all checkouts
PATIENCE_S = 120  # for another run of the same machine
IN_USE = 3  # the exit status
ENDS = signal.SIGTERM, signal.SIGHUP, signal.SIGINT


class Busy(Exception):
    """Another run has the machine; the text is for a person."""


def hold(machine, held=None, patience=None):
    """The open file whose lock keeps other runs from the machine of this name, until the last copy
    of it is closed. `held` is one that the caller of this program has. Raises Busy after
    `patience` seconds, PATIENCE_S by default."""
    file = (open(os.path.join(LOCKS, 'vtr-%d-%s.lock' % (os.getuid(), machine)), 'a+',
                 encoding='ascii') if held is None else os.fdopen(held, 'a+', encoding='ascii'))
    patience = PATIENCE_S if patience is None else patience
    end, told = time.monotonic() + patience, False
    while True:
        try:
            fcntl.flock(file, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            file.seek(0)
            why = '%s is in use%s' % (machine, file.read())
            if time.monotonic() >= end:
                file.close()
                raise Busy(why) from None
            if not told:  # it begins as the lines of benchmarks/suite/database.py do
                print('waiting for another program: %s; %d s at most' % (why, patience),
                      file=sys.stderr, flush=True)
                told = True
            time.sleep(0.5)
        else:
            file.truncate(0)
            file.write(' since %s (process %d)' % (time.strftime('%H:%M'), os.getpid()))
            file.flush()
            return file


def started(words, machine, patience=None, pass_fds=(), **options):
    """Starts this program by `words` and gives it the machine's lock, which it keeps until the VM
    is gone, also when its caller has ended. So the caller waits for another run here, and not for
    a console that does not begin. `options` are subprocess.Popen's. Raises Busy as hold() does."""
    with hold(machine, patience=patience) as lock:
        return subprocess.Popen([*words, '--held', str(lock.fileno())],
                                pass_fds=[*pass_fds, lock.fileno()], **options)


def began(runner, number, earlier):
    """Whether the runner has begun the run of this program's process `number`: from then on it is
    not to be ended, since it keeps the machine's lock. `earlier` are the consoles of runs before,
    one of which can have had the same number."""
    return any(str(path / 'console.txt') not in earlier
               for path in pathlib.Path(runner, 'out').glob('r*-%d' % number))


def words_in(said):
    """Why, for who started this program and has what it said, after the exit status IN_USE."""
    return re.findall(r'^hv_run: (.* is in use.*)', said, re.M)[-1]


def goes_on(out, own):
    """Since when another run than `own` goes on, by the newest folder without a result: one that
    has no lock, since its hv_run.py was killed or is an older one. Empty when there is none."""
    runs = [(int(name[1]), path) for path in out.iterdir()
            if path.name != own and (name := re.fullmatch(r'r(\d+)-\d+', path.name))]
    if not runs or (max(runs)[1] / 'result.json').exists():
        return ''
    return ' since %s (run %s)' % (time.strftime('%H:%M', time.localtime(max(runs)[0])),
                                   max(runs)[1].name)


def take_away(image):
    """The runner may just be copying it, and then nobody can delete it."""
    end = time.monotonic() + BEGINS_S
    while True:
        try:
            return image.unlink(missing_ok=True)
        except OSError as why:
            if time.monotonic() > end:
                print('hv_run: %s stays: %s' % (image, why), file=sys.stderr)
                return None
        time.sleep(0.25)


def wsl_path(windows):
    """Where WSL has a path of a Windows drive."""
    drive = re.fullmatch(r'([A-Za-z]):\\(.*)', windows)
    if not drive:
        sys.exit('hv_run: not a path on a drive: ' + windows)
    return pathlib.Path('/mnt', drive[1].lower(), *drive[2].split('\\'))


def event(text):
    at, colon, action = text.partition(':')
    if not colon or not at.isdigit():
        raise argparse.ArgumentTypeError('not SECONDS:ACTION: ' + text)
    return {'at': int(at), 'do': action}


def parse(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('image', type=pathlib.Path, nargs='?')
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--seconds', type=int, default=30)
    ap.add_argument('--until', action='append', default=[])
    ap.add_argument('--expect', action='append', default=[])
    ap.add_argument('--network', action='store_true')
    ap.add_argument('--memory', type=int, default=512)
    ap.add_argument('--cores', type=int, default=1)
    ap.add_argument('--event', action='append', type=event, default=[],
                    metavar='SECONDS:ACTION')
    ap.add_argument('--console-closed', action='store_true',
                    help='connect nothing to the console until the event open-console')
    ap.add_argument('--screens', type=pathlib.Path)
    ap.add_argument('--machine', choices=MACHINES, default='vtr-test')
    ap.add_argument('--runner', type=pathlib.Path, help='its folder, where it is another one')
    ap.add_argument('--held', type=int, help=argparse.SUPPRESS)  # the lock's file, from started()
    args = ap.parse_args(argv)
    if bool(args.image) == args.check:
        ap.error('an image, or --check')
    args.runner = args.runner or MACHINES[args.machine][0]
    return args


def png(width, height, pixels):
    """A PNG file of the runner's picture: rows from the top, 5-6-5 bits, low byte first."""
    if len(pixels) != 2 * width * height:
        raise ValueError('%d bytes for %dx%d' % (len(pixels), width, height))
    rows = bytearray()
    for y in range(height):
        rows.append(0)  # no filter
        for (value,) in struct.iter_unpack('<H', pixels[2 * width * y:2 * width * (y + 1)]):
            red, green, blue = value >> 11, value >> 5 & 63, value & 31
            rows += bytes((red << 3 | red >> 2, green << 2 | green >> 4, blue << 3 | blue >> 2))

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack(
            '>I', zlib.crc32(kind + data))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2,
                                                              0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(bytes(rows))) + chunk(b'IEND', b''))


def find_pixels(data, size):
    """The `size` bytes of pixels in what Hyper-V gave, and in words how they were told from the
    rest: the pixels alone, or with four bytes more, at one end, that are a length. The pixels
    are None when nothing explains the bytes, or two readings do."""
    if len(data) == size:
        return data, 'the pixels alone'
    if len(data) != size + 4:
        return None, '%d bytes for %d of pixels' % (len(data), size)
    lengths = {size: 'the length of the pixels', size + 4: 'the length of all bytes'}
    found = [
        (pixels, '%s, %s-endian, %s them' % (lengths[int.from_bytes(four, order)], order, place))
        for four, pixels, place in ((data[:4], data[4:], 'before'), (data[-4:], data[:-4], 'after'))
        for order in ('big', 'little') if int.from_bytes(four, order) in lengths]
    if len(found) == 1:
        return found[0]
    return None, '4 bytes more than the pixels, %s: first %s, last %s' % (
        'a length at both ends' if found else 'and no length', data[:8].hex(' '),
        data[-8:].hex(' '))


def save_screens(files, folder):
    """The run's pictures as PNG files in `folder`, each named on the console. One whose bytes
    cannot be explained is copied there as it is. Whether all could."""
    folder.mkdir(parents=True, exist_ok=True)
    good = True
    for raw in sorted(files.glob('screen-*.rgb565')):
        name = re.fullmatch(r'(screen-\d+)-(\d+)x(\d+)', raw.stem)
        if not name:
            sys.exit('hv_run: not a picture of the runner: ' + raw.name)
        width, height = int(name[2]), int(name[3])
        pixels, how = find_pixels(raw.read_bytes(), 2 * width * height)
        target = folder / (name[1] + '.png' if pixels else raw.name)
        if pixels:
            target.write_bytes(png(width, height, pixels))
        else:
            shutil.copyfile(raw, target)
            good = False
        print('--- %s (%s)' % (target, how))
    return good


def start_task(machine):
    subprocess.run([SCHTASKS, '/run', '/tn', MACHINES[machine][1]], check=True,
                   stdout=subprocess.DEVNULL)


def run(args, inbox, start):
    """The result, and the folder of the run's files."""
    name = 'r%d-%d' % (time.time(), os.getpid())
    out = args.runner / 'out'
    inbox.mkdir(parents=True, exist_ok=True)
    image = inbox / (name + '.vhdx')
    refused = out / 'result.json'  # a refused request has no folder of its own
    before = refused.stat().st_mtime_ns if refused.exists() else None
    try:
        request = {'id': name, 'check': True}
        if args.image:
            shutil.copyfile(args.image, image)
            request = {
                'id': name, 'image': image.name, 'seconds': args.seconds, 'until': args.until,
                'network': args.network, 'memory_mb': args.memory, 'cores': args.cores,
                'events': args.event}
        if args.console_closed:  # a runner that does not know the field refuses it
            request['console_closed'] = True
        (inbox / 'request.json').write_text(json.dumps(request))
        start(args.machine)
        began = time.monotonic()
        deadline = began + args.seconds + RUN_MARGIN_S
        result = out / name / 'result.json'
        while not result.exists():
            if refused.exists() and refused.stat().st_mtime_ns != before:
                result = refused
                break
            if (time.monotonic() > began + BEGINS_S and not (out / name).exists()
                    and (since := goes_on(out, name))):
                raise Busy('%s is in use%s' % (args.machine, since))
            if time.monotonic() > deadline:
                sys.exit('hv_run: no result in time; is another run going on?')
            time.sleep(0.25)
        return json.loads(result.read_text(encoding='utf-8-sig')), out / name
    finally:
        take_away(image)


def main(argv=None, start=start_task):
    args = parse(argv)
    config = args.runner / 'config.json'
    if not config.exists():
        sys.exit('hv_run: no runner in %s (tools/hyperv/README.md installs it)' % args.runner)
    installed = json.loads(config.read_text(encoding='utf-8-sig'))
    if installed.get('vm', 'vtr-test') != args.machine:
        sys.exit('hv_run: the runner in %s is for %s' % (args.runner, installed.get('vm')))
    inbox = wsl_path(installed['inbox'])
    try:
        with hold(args.machine, args.held):
            ended, files = run(args, inbox, start)
    except Busy as why:
        print('hv_run: %s' % why, file=sys.stderr)
        return IN_USE

    console = files / 'console.txt'
    said = console.read_text(errors='replace') if console.exists() else ''
    print(said)
    log = files / 'hyperv-log.txt'
    if log.exists():
        print("--- Hyper-V's log\n" + log.read_text(encoding='utf-8-sig', errors='replace'))
    pictured = not args.screens or save_screens(files, args.screens)
    print('--- ' + json.dumps(ended))
    missing = [text for text in args.expect if text not in said]
    for text in missing:
        print('hv_run: not said: ' + text)
    return 0 if ended['ok'] and pictured and not missing else 1


def end_in_order(sig, _):
    """A signal that ends this program lets it take its image away first, once."""
    for each in ENDS:
        signal.signal(each, signal.SIG_IGN)
    sys.exit(128 + sig)


def as_program(argv=None, start=start_task):
    for each in ENDS:
        signal.signal(each, end_in_order)
    return main(argv, start)


if __name__ == '__main__':
    sys.exit(as_program())
