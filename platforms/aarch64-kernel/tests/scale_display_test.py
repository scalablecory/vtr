#!/usr/bin/env python3
"""The scale display's image (hal/raspberry-pi/examples/scale_display_pi.cpp) on QEMU's Raspberry Pi
3B: this test is the scale, at the Pi's PL011, and reads the screen: each weight, and that none is
there once the scale is silent. QEMU knows neither the pins nor the baud rate. The image does not
end by itself."""
import argparse
import os
import sys
import time

import parcel_counter_test
from parcel_counter_test import qemu_run

SWITCH = '\x01c'  # between the serial port and QEMU's monitor
# The last one fills the program's room for a line, and with its end more than the UART's memory:
# both are 32 characters.
WEIGHTS = ['12.50 kg', '12.75 kg', '0' * 24 + '13.00 kg']
SILENT = 'No weight for '


def main():
    options = argparse.ArgumentParser(description=__doc__)
    options.add_argument('image')
    options.add_argument('--dtb', required=True)
    options.add_argument('--seconds', type=float, default=50)
    options = options.parse_args()
    pi = qemu_run.Guest(options.image, arch='aarch64-kernel', machine='raspi3b', dtb=options.dtb,
                        monitor=True, input_text=SWITCH, echo=False)
    picture = os.path.join(pi.tmp, 'screen.ppm')
    end = time.monotonic() + options.seconds
    tops = []  # what the top line showed

    def write(text):
        pi.proc.stdin.write(text.encode())
        pi.proc.stdin.flush()

    def send(text):
        """To the serial port. What the UART has no room for yet goes on only while the port, and
        not the monitor, is what QEMU's input belongs to."""
        write(SWITCH + text)
        time.sleep(0.5)
        write(SWITCH)

    def look():
        """The screen's lines, none before there is one."""
        write('screendump %s\n' % picture)
        time.sleep(0.5)
        seen = parcel_counter_test.read_screen(picture)
        if not seen:
            return []
        if seen[0][0] and seen[0][0] not in tops:
            tops.append(seen[0][0])
        return seen[0]

    def goes_on():
        return time.monotonic() < end and pi.proc.poll() is None

    try:
        # The first one begins before the program does: the UART holds its first character, and the
        # rest comes when the port listens. The scale sends each until it is shown: the first line
        # after a silence is not trusted.
        for weight in WEIGHTS:
            lines = []
            while goes_on() and not (lines and lines[0] == weight):
                send(weight + '\r\n')
                lines = look()
            if not lines or lines[0] != weight:
                print('FAIL: %r is not on the screen:' % weight, tops)
                return 1
        send('99.99 kg')  # and no line end
        lines = look()
        while goes_on() and not lines[0].startswith(SILENT):
            lines = look()
        print('\n'.join(['the screen shows:'] + [' | ' + line for line in lines if line]))
        if not lines[0].startswith(SILENT):
            print('FAIL: the scale is silent, and an old weight stays:', lines[0])
            return 1
        wrong = [top for top in tops if top not in WEIGHTS and not top.startswith(SILENT)]
        if wrong:
            print('FAIL: no scale sent this:', wrong)
            return 1
        return 0
    finally:
        pi.kill()


if __name__ == '__main__':
    sys.exit(main())
