#!/usr/bin/env python3
"""Reads one simulated device with the measuring kit: a plain filter must be called one, with the
right bass. The ctest test measuring_kit_test, whose limits are in ../CMakeLists.txt; run.py beside
this tries all the devices. No sound device is opened: everything is files.

    once.py KIT SIMULATE
"""
import concurrent.futures
import pathlib
import subprocess
import sys
import tempfile


def main():
    kit, simulate = (pathlib.Path(each).resolve() for each in sys.argv[1:3])
    with tempfile.TemporaryDirectory() as name:
        folder = pathlib.Path(name)
        test, cable, device = (folder / each for each in ('test.wav', 'cable.wav', 'device.wav'))

        def run(*words):
            done = subprocess.run([str(each) for each in words], timeout=100, text=True,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            if done.returncode != 0:
                sys.exit('%s ended with %d:\n%s' % (words[0], done.returncode, done.stdout))
            return done.stdout

        run(kit, 'signal', test, 12)
        with concurrent.futures.ThreadPoolExecutor() as pool:
            made = [pool.submit(run, simulate, test, cable, 'begin=1.2', 'ppm=50', 'volume=-2',
                                'seed=2'),
                    pool.submit(run, simulate, test, device, 'begin=2.3', 'ppm=50', 'bass=0.8',
                                'volume=-12')]
            for each in made:
                each.result()
        said = run(kit, 'read', test, cable, device, folder / 'device')
        # The unit's curve and the one it is compared with are both Contour's. So the curve is
        # also compared with a number, which changes when Contour does.
        for words in ('FOUND: plain\n', 'IT IS A PLAIN FILTER', 'nearest at bass 0.80, treble 0.0',
                      'Curve: +12.0 dB at 29 Hz'):
            if words not in said:
                print('the kit does not say "%s", but:\n%s' % (words.strip(), said))
                return 1
        if not (folder / 'device.csv').read_text().startswith('hz,db,'):
            print('the curve was not written')
            return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
