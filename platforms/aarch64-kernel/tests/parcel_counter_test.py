#!/usr/bin/env python3
"""The parcel counter's image (hal/raspberry-pi/examples/parcel_counter_pi.cpp) on QEMU's Raspberry
Pi 3B, used as a person uses it: codes are typed on a USB keyboard behind a hub, as a scanner types
them, and the test reads the screen. The image prints nothing and does not end by itself."""
import argparse
import os
import pathlib
import re
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/test-runner'))
import qemu_run  # noqa: E402
import screen_text  # noqa: E402

CODES = ['4006381333931', '5901234123457', '9771234567003']
WIDTH, HEIGHT = 640, 360


def read_screen(path):
    """The lines of the screen, and the color behind the first; None before there is a picture."""
    try:
        width, height, rgb = qemu_run.read_ppm(path)
    except (OSError, ValueError, IndexError):
        return None
    if (width, height) != (WIDTH, HEIGHT) or len(rgb) != 3 * width * height:
        return None
    shapes = {tuple(rows): code for code, rows in screen_text.load_font().items()}
    lines = []
    for row in range(height // screen_text.GLYPH_H):
        top = row * screen_text.GLYPH_H
        paper = rgb[top * width * 3:top * width * 3 + 3]
        lines.append(screen_text.read_text(rgb, width, 0, top, width // screen_text.GLYPH_W, 1,
                                           shapes, paper))
    return lines, rgb[:3]


def main():
    options = argparse.ArgumentParser(description=__doc__)
    options.add_argument('image')
    options.add_argument('--dtb', required=True)
    options.add_argument('--seconds', type=float, default=40)
    options = options.parse_args()
    pi = qemu_run.Guest(options.image, arch='aarch64-kernel', machine='raspi3b', dtb=options.dtb,
                        devices=['usb-hub,port=1', 'usb-kbd,port=1.3'], monitor=True,
                        input_text='\x01c', echo=False)
    picture = os.path.join(pi.tmp, 'screen.ppm')
    end = time.monotonic() + options.seconds

    def tell(command):
        pi.proc.stdin.write((command + '\n').encode())
        pi.proc.stdin.flush()

    def look_until(wanted):
        """The screen once `wanted` holds of it, and True; else the last one, and False."""
        seen = None
        while time.monotonic() < end and pi.proc.poll() is None:
            tell('screendump ' + picture)
            time.sleep(0.5)
            seen = read_screen(picture) or seen
            if seen and wanted(*seen):
                return seen, True
        return seen, False

    try:
        seen, well = look_until(lambda lines, paper: re.fullmatch('[0-9]+ °C', lines[0]))
        if not well:
            print('FAIL: no heat on the screen:', seen)
            return 1
        # What is typed within a second of the scanner's start may be the rest of a code: the screen
        # would ask for it again. Hence the first wait.
        time.sleep(4)
        for number, code in enumerate(CODES, 1):
            for key in code:
                tell('sendkey %s 20' % key)
                time.sleep(0.06)
            tell('sendkey ret 20')
            line = '%d  %s' % (number, code)
            seen, well = look_until(lambda lines, paper, at=number, want=line: lines[at] == want)
            if not well:
                print('FAIL: parcel %r is not on the screen:' % line, seen)
                return 1
        lines, paper = seen
        if paper[2] <= paper[0]:
            print('FAIL: the top line is not blue but', paper.hex())
            return 1
        print('\n'.join(['the screen shows:'] + [' | ' + line for line in lines if line]))
        return 0
    finally:
        pi.kill()
        # The program's own lines (a panic, a failure to start), without the monitor's echo.
        for line in pi.output.splitlines():
            if '(qemu)' not in line:
                print('serial:', line)


if __name__ == '__main__':
    sys.exit(main())
