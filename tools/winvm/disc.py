#!/usr/bin/env python3
"""Which Windows a setup disc holds, read from its image without mounting it.

    python3 -I tools/winvm/disc.py WINDOWS.iso

The image is not trusted: every length is checked, and only the few structures on the way to
sources/install.wim (or .esd) are read. UDF is ECMA-167 with OSTA's UDF 1.02, as Microsoft's
discs have it; the images' list is the XML at the end of a WIM file, by Microsoft's description
of the format.
"""
from pathlib import Path
import struct
import sys
import xml.etree.ElementTree as tree

SECTOR = 2048
MOST_DIRECTORY = 1 << 20
MOST_XML = 4 << 20


class Unknown(Exception):
    """The image is not a disc that can be read here."""


def _need(true, why):
    if not true:
        raise Unknown(why)


class Disc:
    def __init__(self, file):
        self._file = file
        anchor = self._sector(256, 2, 'no UDF disc')
        length, at = struct.unpack_from('<II', anchor, 16)
        self._start = root = None
        for sector in range(at, at + min(length // SECTOR, 64)):
            raw = self._read(sector * SECTOR, SECTOR)
            kind, = struct.unpack_from('<H', raw)
            if kind == 5:
                self._start, = struct.unpack_from('<I', raw, 188)
            elif kind == 6:
                _need(struct.unpack_from('<I', raw, 212)[0] == SECTOR, 'another block size')
                root = struct.unpack_from('<I', raw, 252)[0]
            elif kind == 8:
                break
        _need(self._start is not None and root is not None, 'no volume in it')
        files = self._sector(self._start + root, 256, 'no list of files')
        self._root = struct.unpack_from('<I', files, 404)[0]

    def _read(self, at, length):
        self._file.seek(at)
        raw = self._file.read(length)
        _need(len(raw) == length, 'the image ends too early')
        return raw

    def _sector(self, number, kind, why):
        raw = self._read(number * SECTOR, SECTOR)
        _need(struct.unpack_from('<H', raw)[0] == kind, why)
        return raw

    def _extents(self, block):
        """(length, [(position, length)], bytes in the entry itself or None) of a file."""
        raw = self._read((self._start + block) * SECTOR, SECTOR)
        kind, = struct.unpack_from('<H', raw)
        _need(kind in (261, 266), 'an entry that is no file')
        length, = struct.unpack_from('<Q', raw, 56)
        head = 176 if kind == 261 else 216
        extra, used = struct.unpack_from('<II', raw, head - 8)
        _need(head + extra + used <= SECTOR, 'an entry longer than its block')
        table = raw[head + extra:head + extra + used]
        form = struct.unpack_from('<H', raw, 34)[0] & 7
        if form == 3:
            return length, [], table[:length]
        _need(form in (0, 1), 'an unknown form of addresses')
        step, found = (8, 16)[form], []
        for at in range(0, len(table) - step + 1, step):
            size, position = struct.unpack_from('<II', table, at)
            if size == 0:
                break
            _need(size >> 30 == 0, 'a file with holes')
            found.append(((self._start + position) * SECTOR, size))
        return length, found, None

    def read(self, block, at, length):
        size, extents, own = self._extents(block)
        _need(0 <= at and at + length <= size, 'past the end of a file')
        if own is not None:
            return own[at:at + length]
        out = b''
        for position, extent in extents:
            if at < extent and len(out) < length:
                out += self._read(position + at, min(extent - at, length - len(out)))
                at = 0
            else:
                at -= min(at, extent)
        _need(len(out) == length, 'a file shorter than it says')
        return out

    def size(self, block):
        return self._extents(block)[0]

    def names(self, block):
        """{name in small letters: block} of a directory."""
        size = self.size(block)
        _need(size <= MOST_DIRECTORY, 'a directory too large')
        raw, at, found = self.read(block, 0, size), 0, {}
        while at + 38 <= len(raw):
            _need(struct.unpack_from('<H', raw, at)[0] == 257, 'a directory that is damaged')
            flags, letters = raw[at + 18], raw[at + 19]
            target, = struct.unpack_from('<I', raw, at + 24)
            extra, = struct.unpack_from('<H', raw, at + 36)
            name = raw[at + 38 + extra:at + 38 + extra + letters]
            if name and not flags & 0b1100:  # neither deleted nor the directory above
                wide = 'utf-16-be' if name[0] == 16 else 'latin-1'
                found[name[1:].decode(wide, 'replace').lower()] = target
            at += (38 + extra + letters + 3) // 4 * 4
        return found

    def find(self, *path):
        block = self._root
        for name in path:
            block = self.names(block).get(name)
            if block is None:
                return None
        return block


def windows(path):
    """[{index, name, edition, build, arch, languages}] of the Windows images on a disc."""
    with open(path, 'rb') as file:
        disc = Disc(file)
        block = disc.find('sources', 'install.wim') or disc.find('sources', 'install.esd')
        _need(block is not None, 'no sources/install.wim')
        head = disc.read(block, 0, 208)
        _need(head[:8] == b'MSWIM\0\0\0', 'install.wim is no WIM file')
        size, at = struct.unpack_from('<QQ', head, 72)
        size &= (1 << 56) - 1  # the highest byte has flags
        _need(size <= MOST_XML, 'its list is too large')
        text = disc.read(block, at, size).decode('utf-16', 'replace')
    _need('<!' not in text, 'a list with declarations')  # which could make it grow
    try:
        root = tree.fromstring(text)
    except tree.ParseError as why:
        raise Unknown(f'its list is no XML: {why}') from None

    def word(image, name):
        return (image.findtext(name) or '').strip()[:100]
    return [{'index': image.get('INDEX'), 'name': word(image, 'NAME'),
             'edition': word(image, 'WINDOWS/EDITIONID'),
             'kind': word(image, 'WINDOWS/INSTALLATIONTYPE'),
             'build': f'{word(image, "WINDOWS/VERSION/BUILD")}.'
                      f'{word(image, "WINDOWS/VERSION/SPBUILD")}',
             'arch': {'9': 'x64', '12': 'arm64', '0': 'x86'}.get(
                 word(image, 'WINDOWS/ARCH'), word(image, 'WINDOWS/ARCH')),
             'languages': [(each.text or '')[:20]
                           for each in image.findall('WINDOWS/LANGUAGES/LANGUAGE')]}
            for image in root.findall('IMAGE')]


def wrong(path):
    """Why a disc is not the one that `run` is for: a list of sentences, empty if it is."""
    if not Path(path).is_file():
        return [f'not there: {path}']
    try:
        found = windows(path)
    except Unknown as why:
        return [f'{path}: {why}']
    first = next((one for one in found if one['index'] == '1'), None)
    if first is None:
        return [f'{path}: no Windows in it']
    good = first['edition'] == 'EnterpriseEval' and first['arch'] == 'x64' \
        and first['languages'] == ['en-US']
    return [] if good else [f'{path}: not the English Enterprise evaluation for x64: {first}']


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__.split('\n\n')[1].strip())
    for each in windows(sys.argv[1]):
        print(each)
