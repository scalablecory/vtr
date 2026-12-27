"""Writes the seeds of audio_effect_fuzz: formats that are taken and refused, with steps."""

import pathlib
import struct

FLOAT = bytes.fromhex("0300000000001000800000aa00389b71")
PCM = b"\x01" + FLOAT[1:]
HERE = pathlib.Path(__file__).parent / "audio_effect_fuzz_corpus"


def wave(rate: int, channels: int, kind: bytes = FLOAT, bits: int = 32, extra: int = 22) -> bytes:
    """A WAVEFORMATEXTENSIBLE, as wave_format.hpp reads it."""
    frame = channels * bits // 8
    head = struct.pack("<HHIIHHH", 0xFFFE, channels & 0xFFFF, rate, rate * frame % 2**32,
                       frame & 0xFFFF, bits, extra)
    return head + struct.pack("<HI", bits, 3) + kind


def short(tag: int, rate: int, channels: int) -> bytes:
    """A WAVEFORMATEX with 22 bytes behind it that do not count."""
    return struct.pack("<HHIIHHH", tag, channels, rate, 0, 4 * channels, 32, 0) + bytes(22)


def block(value: float, frames: int, channels: int) -> bytes:
    """A step that plays: 2 is a sound, whatever its length."""
    count = frames // 4 * 4 + 2
    return bytes([count]) + struct.pack(">f", value) * count * channels


# 200 Hz, about +10 dB, not deep, on, strength 1, and the way: full, remembers, gives way.
MIDDLE = bytes([2, 160, 0, 1, 218, 1])
LOW = bytes([200, 20, 239, 1, 100, 2])
OFF = bytes([200, 20, 0, 0, 100, 4])
NAN, INF = (b"\xff" + struct.pack(">d", float(x)) for x in ("nan", "inf"))
ODD = NAN + INF + bytes([0, 1]) + NAN + NAN
NOT_KNOWN, KNOWN = b"\0", bytes([1, 80])  # what an earlier time needed: 8 dB
SILENT, TURN = bytes([65]), bytes([0])


def main() -> None:
    HERE.mkdir(exist_ok=True)
    sound = block(0.5, 8, 2)
    steps = sound + TURN + LOW + sound + SILENT * 3 + TURN + OFF + sound
    seeds = {
        "stereo": wave(48000, 2) + b"\x28" + MIDDLE + NOT_KNOWN + steps,
        "off_at_first": wave(48000, 2) + b"\x28" + OFF + NOT_KNOWN + steps,
        "remembers": wave(48000, 2) + b"\x28" + MIDDLE[:5] + b"\x02" + KNOWN + steps,
        "odd_numbers": wave(44100, 2) + b"\x28" + ODD + b"\x01" + NAN + sound + TURN + ODD + sound,
        "odd_samples": wave(48000, 1) + b"\x28" + MIDDLE + NOT_KNOWN + block(float("nan"), 4, 1)
        + block(3e38, 4, 1) + SILENT,
        "sixteen_channels": wave(48000, 16) + b"\x28" + MIDDLE + NOT_KNOWN
        + block(0.25, 4, 16) + SILENT,
        "slow": wave(300, 2) + b"\x28" + MIDDLE + NOT_KNOWN + sound + TURN + LOW + sound,
        "too_slow": wave(30, 2) + b"\x28" + MIDDLE + NOT_KNOWN + sound + TURN + LOW + SILENT,
        "integers": wave(48000, 2, PCM, 24) + b"\x28" + MIDDLE + NOT_KNOWN + sound,
        "short_float": short(3, 48000, 2) + b"\x12" + MIDDLE + NOT_KNOWN + sound,
        "short_pcm": short(1, 48000, 2) + b"\x12" + MIDDLE + NOT_KNOWN + sound,
        "cut_off": wave(48000, 2) + b"\x27",
        "too_many": wave(48000, 16384) + b"\x28",
    }
    for name, content in seeds.items():
        (HERE / name).write_bytes(content)


if __name__ == "__main__":
    main()
