#!/usr/bin/env python3
"""Runs iocp_first (the command given), a Windows program, and orders with the curl that Windows
brings, by the commands that the guide tells its reader to type. Then, without a word unless it
goes wrong: many guests at once while one says nothing, and orders that are none. All of it is
on Windows' loopback."""
import re
import shutil
import subprocess
import sys

CURL = shutil.which('curl.exe') or '/mnt/c/Windows/System32/curl.exe'


def ask(url, *options, stdin=subprocess.DEVNULL):
    return subprocess.Popen([CURL, '-s', '--max-time', '20', *options, url], stdin=stdin,
                            stdout=subprocess.PIPE)


def answer(guest):
    return guest.communicate()[0].decode().replace('\r\n', '\n')


desk = subprocess.Popen(sys.argv[1:], stdout=subprocess.PIPE)
silent = None
try:
    first = desk.stdout.readline().decode().strip()
    here = re.search(r'http://127\.0\.0\.1:(\d+)/', first)
    if not here:
        sys.exit('it does not say where to order: ' + first)
    print(first.replace(here[1], '50123'))
    for dish in 'soup', 'dumplings':
        print('> curl.exe http://127.0.0.1:50123/' + dish)
        print(answer(ask(here[0] + dish)), end='', flush=True)

    silent = ask(here[0].replace('http', 'telnet'), stdin=subprocess.PIPE)
    numbers = [answer(guest) for guest in [ask(here[0] + 'tea') for _ in range(12)]]
    if sorted(numbers) != sorted('Your tea is number %d.\n' % n for n in range(3, 15)):
        sys.exit('twelve teas at once: %r' % numbers)
    ask(here[0].replace('http', 'telnet'), '--max-time', '2',
        stdin=subprocess.PIPE).communicate(b'GET /so')
    if answer(ask(here[0] + 'cake')) != 'Your cake is number 15.\n':
        sys.exit('it took half an order for a whole one')
    for path, options in (('', ()), ('favicon.ico', ()), ('a' * 31, ()), ('a' * 3000, ()),
                          ('soup', ('-d', 'x'))):
        got = answer(ask(here[0] + path, *options))
        if got != 'Order like this: /soup\n':
            sys.exit('%s %s: %r' % (path[:40], options, got))
    if desk.poll() is not None:
        sys.exit('it has ended with %d' % desk.returncode)
finally:
    for program in desk, silent:
        if program:
            program.kill()
            program.wait()
