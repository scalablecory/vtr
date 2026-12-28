#!/usr/bin/env python3
"""The scale display's image (hal/raspberry-pi/examples/scale_display_pi.cpp) on QEMU's Raspberry Pi
3B: this test is the scale, at the Pi's PL011, and reads the screen. QEMU knows neither the pins nor
the baud rate. The image does not end by itself."""
import argparse
import os
import sys
import time

import parcel_counter_test
from parcel_counter_test import qemu_run

SWITCH = '\x01c'  # between the serial port and QEMU's monitor
# The last one fills the program's room for a line, and with its end more than the UART's memory:
# both are 32 characters.
WEIGHTS = ['12.50 kg', '12.75 kg', '13.00 kg of flour in a paper bag']


def main():
    options = argparse.ArgumentParser(description=__doc__)
    options.add_argument('image')
    options.add_argument('--dtb', required=True)
    options.add_argument('--seconds', type=float, default=40)
    options = options.parse_args()
    pi = qemu_run.Guest(options.image, arch='aarch64-kernel', machine='raspi3b', dtb=options.dtb,
                        monitor=True, input_text=SWITCH, echo=False)
    picture = os.path.join(pi.tmp, 'screen.ppm')
    end = time.monotonic() + options.seconds

    def write(text):
        pi.proc.stdin.write(text.encode())
        pi.proc.stdin.flush()

    def send(text):
        """To the serial port. What the UART has no room for yet goes on only while the port, and
        not the monitor, is what QEMU's input belongs to."""
        write(SWITCH + text)
        time.sleep(0.5)
        write(SWITCH)

    def look_until(wanted):
        """The screen once `wanted` holds of its lines, and True; else the last one, and False."""
        seen = None
        while time.monotonic() < end and pi.proc.poll() is None:
            write('screendump %s\n' % picture)
            time.sleep(0.5)
            seen = parcel_counter_test.read_screen(picture) or seen
            if seen and wanted(seen[0]):
                return seen[0], True
        return seen and seen[0], False

    try:
        # The first one begins before the program does: the UART holds its first character, and the
        # rest comes when the port listens. The scale sends it until it is shown.
        for weight in WEIGHTS:
            for _ in range(10 if weight == WEIGHTS[0] else 1):
                send(weight + '\r\n')
                write('screendump %s\n' % picture)
                time.sleep(0.5)
                seen = parcel_counter_test.read_screen(picture)
                if seen and weight in seen[0]:
                    break
            lines, well = look_until(lambda rows, want=weight: want in rows)
            if not well:
                print('FAIL: %r is not on the screen:' % weight, lines)
                return 1
        send('99.99 kg') # and no line end
        time.sleep(1)
        lines, _ = look_until(lambda rows: True)
        print('\n'.join(['the screen shows:'] + [' | ' + line for line in lines if line]))
        wrong = [line for line in lines
                 if line and line not in WEIGHTS and 'bad lines so far' not in line.lower()]
        if wrong:
            print('FAIL: no scale sent this:', wrong)
            return 1
        return 0
    finally:
        pi.kill()


if __name__ == '__main__':
    sys.exit(main())
