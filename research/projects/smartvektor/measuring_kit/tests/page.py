#!/usr/bin/env python3
"""Makes a page of two simulated devices with the kit and tries its player in a headless browser,
where nothing makes a sound (player.html beside this).

    page.py FOLDER [--shot FILE.png]        FOLDER as run.py's; exit 0 when all is right
"""
import pathlib
import subprocess
import sys

import loudness
import run

HERE = pathlib.Path(__file__).resolve().parent


def wrong_forms(folder):
    """What is wrong with the forms of a unit whose sides differ, and of one recorded too softly."""
    texts = {}
    for name in ('third_lopsided', 'third_steep'):
        cable, out, _ = run.make(folder, name)
        page = folder / (name + '.html')
        run.run(run.KIT, 'read', folder / 'test.wav', cable, out, folder / name, page)
        texts[name] = page.read_text(encoding='utf-8')
    failed = loudness.wrong(texts['third_lopsided'], 2.5)
    if 'class=version' in texts['third_steep'] or 'not among the forms' not in texts['third_steep']:
        failed.append('a form was raised by more than the page allows, or left out in silence')
    return failed


def main():
    folder = pathlib.Path(sys.argv[1])
    folder.mkdir(parents=True, exist_ok=True)
    for name in ('kit.cpp', 'tests/simulate.cpp', 'tests/trial.cpp'):
        run.build(HERE.parent / name)
    run.run(run.KIT, 'signal', folder / 'test.wav', run.SONG)
    cable, _ = run.recorded(folder, 'cable', run.SIMULATE,
                            ['begin=1.2', 'ppm=50', 'volume=-2', 'seed=2'])
    run.recorded(folder, 'second_cable', run.TRIAL, ['cable', 2.4, 0.4, 21, 11, -2])
    if failed := wrong_forms(folder):
        print('\n'.join(failed))
        return 1
    pairs = []
    for name in ('filter', 'moving'):
        _, out, _ = run.make(folder, name)
        pairs += [out, folder / name]
    page = folder / 'page.html'
    run.run(run.KIT, 'read', folder / 'test.wav', cable, *pairs, page)
    text = page.read_text(encoding='utf-8')
    for part in ('<li>moving turns the sound up and down with its level', ', and not filter.',
                 'IT IS A PLAIN FILTER', 'IT FOLLOWS THE LEVEL'):
        if part not in text:
            print('the page does not say "%s"' % part)
            return 1
    return subprocess.run([sys.executable, run.ROOT / 'tools/browser/run_page.py',
                           '--mount', '/', HERE, '--mount', '/page.html', page, *sys.argv[2:],
                           'player.html'], check=False).returncode


if __name__ == '__main__':
    sys.exit(main())
