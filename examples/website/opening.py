"""The opening of a recording, for make_site.py: a GIF's frames up to the first one that stands for
a second or more, which in hello-web's recording are the boot and the first requests, at half of
the whole one's size. The frames are copied as they are; the last one stands for STANDS."""
from tree import Stale

RESTS = 100  # hundredths of a second
STANDS = 300


def blocks_end(data, at):
    """Where the data blocks at AT end."""
    while data[at]:
        at += data[at] + 1
    return at + 1


def colors(flags):
    """How many bytes the table of colors has that FLAGS tell of."""
    return 3 * 2 ** ((flags & 7) + 1) if flags & 128 else 0


def opening(data):
    """The GIF DATA up to its first rest."""
    if data[:6] != b'GIF89a':
        raise Stale('the recording is no GIF')
    at = 13 + colors(data[10])
    delay = 0  # where the next frame says how long it stands
    while at < len(data) and data[at] != 0x3B:
        if data[at] == 0x21:
            if data[at + 1] == 0xF9:
                delay = at + 4
            at = blocks_end(data, at + 2)
            continue
        at = blocks_end(data, at + 11 + colors(data[at + 9]))
        if delay and int.from_bytes(data[delay:delay + 2], 'little') >= RESTS:
            return data[:delay] + STANDS.to_bytes(2, 'little') + data[delay + 2:at] + b'\x3b'
        delay = 0
    raise Stale('the recording never rests: no frame stands for a second')
