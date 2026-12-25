"""contour_wav makes, byte for byte, what the web page makes of the same files.

    same_as_page_test.py [EMULATOR...] CONTOUR_WAV

page_test.txt has what the page's module gave in a browser (contour_page_test compares it on the
preset `wasm`): for each file its form, the knobs, how far it was turned down, and the SHA-256 of
the file and of the result. This makes the same file, asks contour_wav, and compares. It also
checks the turn: with a tenth of a decibel less the command refuses the result as too loud."""
import hashlib
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

FORMATS = {'u8': (1, 1), 's16': (1, 2), 's24': (1, 3), 's32': (1, 4), 'f32': (3, 4), 'f64': (3, 8)}
LINE = re.compile(r'(\w+), (\d+) Hz, channels (\d+), frames (\d+), tidy (\w+), strength (\S+), '
                  r'bass (\S+), treble (\S+), hold (\w+): input (\w+), bits (\d+), '
                  r'turned (\S+), result (\w+)')


def sample(kind, value, low):
    """The bytes of one sample; mirrored in sounds.js."""
    if kind == 'u8':
        return bytes([(value >> 8) + 128])
    if kind == 's16':
        return struct.pack('<h', value)
    if kind == 's24':
        return struct.pack('<Bh', low, value)
    if kind == 's32':
        return struct.pack('<i', value * 65536 + low)
    return struct.pack('<f', value / 16384) if kind == 'f32' else struct.pack('<d', value / 65536)


def wav(kind, rate, channels, frames, tidy):
    """The file that sounds.js makes."""
    tag, width = FORMATS[kind]
    fmt = struct.pack('<HHIIHH', 0xfffe if channels > 2 else tag, channels, rate,
                      rate * channels * width, channels * width, width * 8)
    if channels > 2:
        fmt += struct.pack('<HHIH', 22, width * 8, 0, tag) + bytes.fromhex(
            '000000001000800000aa00389b71')
    seed, data, half = 1, bytearray(), rate // 120
    for frame in range(frames):
        wave = 20000 if frame // half % 2 else -20000
        for _ in range(channels):
            seed = (seed * 1664525 + 1013904223) & 0xffffffff
            data += sample(kind, wave + (seed >> 19) - 4096, seed & 255)
    other = b'' if tidy else b'LIST' + struct.pack('<I', 5) + b'words\0'
    body = (b'WAVE' + other + b'fmt ' + struct.pack('<I', len(fmt)) + fmt + b'data'
            + struct.pack('<I', len(data)) + data + b'\0' * (len(data) % 2) + other)
    return b'RIFF' + struct.pack('<I', len(body)) + body


def main():
    command = [*sys.argv[1:-1], str(Path(sys.argv[-1]).resolve())]
    lines = LINE.findall(Path(__file__).with_name('page_test.txt').read_text(encoding='utf-8'))
    assert len(lines) >= 10, 'page_test.txt has %d results' % len(lines)
    assert {line[0] for line in lines} == set(FORMATS)
    turns = 0
    with tempfile.TemporaryDirectory() as folder:
        source, out, config = (Path(folder) / name for name in ('in.wav', 'out.wav', 'settings'))
        for kind, rate, channels, frames, tidy, *knobs, given, bits, turned, result in lines:
            name = ' '.join((kind, rate, channels, *knobs))
            made = wav(kind, int(rate), int(channels), int(frames), tidy == 'true')
            assert hashlib.sha256(made).hexdigest() == given, name + ': another input'
            source.write_bytes(made)

            def run(gain, knobs=knobs, bits=bits):
                out.unlink(missing_ok=True)
                hold = {'true': 'on', 'false': 'off'}[knobs[3]]
                config.write_text(
                    'strength = %s\nbass_db = %s\ntreble_db = %s\nhold = %s\ngain_db = %s\n'
                    'output = pcm%s\n' % (*knobs[:3], hold, gain, bits))
                return subprocess.run([*command, str(source), str(out), str(config)],
                                      capture_output=True, text=True, timeout=60, check=False)

            ran = run(turned)
            assert ran.returncode == 0, name + ': ' + ran.stderr
            assert hashlib.sha256(out.read_bytes()).hexdigest() == result, name + ': differs'
            if float(turned) < 0:
                turns += 1
                ran = run('%.1f' % (float(turned) + 0.1))
                assert ran.returncode == 1 and 'overrange' in ran.stderr, name + ': turned too far'
    assert 0 < turns < len(lines), 'files that are turned down, and others'
    print('%d files, the same bytes; %d of them turned down' % (len(lines), turns))


if __name__ == '__main__':
    main()
