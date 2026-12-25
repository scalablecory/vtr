"""A FAT32 image that the machine has as a USB stick: how files get in, and results out.

It is made and read with mtools, while the machine is off. What comes out was written by the
guest: names are checked here, and contents are data to whoever reads them.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess

LABEL = 'VTRFILES'
BYTES = 1 << 30
MOST_OUT = 64 << 20  # of results from one start
NAME = re.compile(r'[A-Za-z0-9][A-Za-z0-9._-]{0,99}')


class Unreadable(Exception):
    """The image cannot be used, or holds what it should not."""


def _mtools(*command):
    # Without the check mtools refuses an image whose size fits no real disk's geometry.
    done = subprocess.run([str(part) for part in command], capture_output=True, text=True,
                          errors='replace', env={**os.environ, 'MTOOLS_SKIP_CHECK': '1'})
    if done.returncode != 0:
        raise Unreadable(f'{command[0]}: {done.stderr.strip()}')
    return done.stdout


def make(image, folder):
    """A new image with all that `folder` holds, and an empty folder `out`."""
    image = Path(image)
    image.unlink(missing_ok=True)
    with open(image, 'wb') as file:
        file.truncate(BYTES)
    _mtools('mformat', '-i', image, '-F', '-T', BYTES // 512, '-h', 255, '-s', 63, '-v', LABEL,
            '::')
    for entry in sorted(Path(folder).iterdir()):
        _mtools('mcopy', '-s', '-Q', '-i', image, entry, '::/')
    _mtools('mmd', '-i', image, '::/out')


def results(image, folder):
    """Copies the plain files of `out` to `folder`, which must not exist. Returns their names."""
    folder = Path(folder)
    listed = _mtools('mdir', '-b', '-i', image, '::/out').splitlines()
    names = [line.removeprefix('::/out/') for line in listed if line.strip()]
    for name in names:
        if not NAME.fullmatch(name.rstrip('/')):
            raise Unreadable(f'a result with a strange name: {name!r}')
    if names:  # mdu does not find an empty folder
        # Its last line is the folder's own sum.
        clusters = int(_mtools('mdu', '-a', '-i', image, '::/out').split()[-1])
        if clusters * cluster_bytes(image) > MOST_OUT:
            raise Unreadable('the results are too large')
    folder.mkdir(parents=True)
    for name in names:
        if not name.endswith('/'):
            _mtools('mcopy', '-n', '-i', image, f'::/out/{name}', folder / name)
    return sorted(name for name in names if not name.endswith('/'))


def cluster_bytes(image):
    with open(image, 'rb') as file:
        sector = file.read(16)
    return int.from_bytes(sector[11:13], 'little') * sector[13]


def available():
    return all(shutil.which(tool) for tool in ('mformat', 'mcopy', 'mmd', 'mdir', 'mdu'))
