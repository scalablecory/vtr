#!/usr/bin/env python3
"""What the suite's calls to the databases in their machine do: the connection (../control.py), the
calls over it (../there.py) and who takes them there (../serve.py). No machine and no database runs.

Usage: there_test.py
"""
import json
import os
import pathlib
import socket
import sys
import tempfile
import threading
import unittest
from unittest import mock

MACHINE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [MACHINE, os.path.dirname(MACHINE)]
import control  # noqa: E402
import database  # noqa: E402
import serve  # noqa: E402
import there  # noqa: E402

# An ssh whose master is a file. Like the real one it doesn't become a master where such a file is.
SSH = '''#!/usr/bin/env python3
import os, sys
words = sys.argv[1:]
master = words[words.index('-S') + 1]
with open(os.path.join(os.path.dirname(__file__), 'calls'), 'a', encoding='utf-8') as calls:
    calls.write(' '.join(words) + chr(10))
def alive():
    return os.path.exists(master) and open(master, encoding='utf-8').read() == 'alive'
if '-M' in words and not os.path.exists(master):
    open(master, 'w', encoding='utf-8').write('alive')
elif '-M' not in words and not alive():
    sys.exit(255)
'''


def folder_of(test):
    return test.enterContext(tempfile.TemporaryDirectory(prefix='there-test-'))


class Connection(unittest.TestCase):
    def setUp(self):
        folder = folder_of(self)
        self.calls = pathlib.Path(folder, 'calls')
        ssh = pathlib.Path(folder, 'ssh')
        ssh.write_text(SSH, encoding='utf-8')
        ssh.chmod(0o755)
        self.enterContext(mock.patch.dict(
            os.environ, PATH=folder + os.pathsep + os.environ['PATH']))
        self.way = control.Control('key', 'ssh-ed25519 AAAA', ['-p', '7'])
        self.addCleanup(self.way.close)

    def masters(self):
        """The calls that made a connection."""
        return [line for line in self.calls.read_text(encoding='utf-8').splitlines()
                if ' -M ' in line]

    def test_one_that_was_killed_is_made_again_with_all_its_sockets(self):
        self.way.forward('/here', '/there')
        self.way.forward('/gone', '/there')
        self.way.end_forward('/gone', '/there')
        self.way.run('true')
        self.assertEqual(len(self.masters()), 1)
        pathlib.Path(self.way.path('master')).write_text('killed', encoding='utf-8')
        self.way.run('true')
        self.assertEqual(len(self.masters()), 2)
        self.assertIn('-L /here:/there', self.masters()[1])
        self.assertNotIn('/gone', self.masters()[1])


class There(unittest.TestCase):
    """there.Databases.call() over a socket that a thread answers."""

    def ask(self, *answers):
        """What a call gives when each connection gets the next of `answers`; and what was asked."""
        its = object.__new__(there.Databases)
        its.way, its.name = mock.Mock(), 'shop'
        its.calls = os.path.join(folder_of(self), 'calls')
        asked = []

        def answer():
            for each in answers:
                line, _ = listener.accept()
                with line, line.makefile('rw', encoding='utf-8') as file:
                    asked.append(json.loads(file.readline()))
                    file.write(each)
        with socket.socket(socket.AF_UNIX) as listener:
            listener.bind(its.calls)
            listener.listen()
            listener.settimeout(10)
            thread = threading.Thread(target=answer)
            thread.start()
            try:
                return its.call('send_signal', name='memcached', sig=19), asked
            finally:
                thread.join()

    def test_it_asks_again_while_nobody_answers_yet(self):
        wanted = {'call': 'send_signal', 'name': 'memcached', 'sig': 19}
        self.assertEqual(self.ask('', '{"gave": 7}\n'), (7, [wanted, wanted]))

    def test_what_failed_there_fails_here_with_its_words(self):
        with self.assertRaisesRegex(database.Missing, 'no room'):
            self.ask('{"why": "no room"}\n')


class Serve(unittest.TestCase):
    def setUp(self):
        self.made = self.enterContext(mock.patch.object(database, 'Databases'))
        self.set = serve.Set('10.0.0.7', 25000, 26000)

    def test_they_get_the_address_the_ports_and_the_settings(self):
        self.set.answer('{"call": "start", "more": {"ssl": "off"}, "cold": 9}')
        self.made.assert_called_once_with(more={'ssl': 'off'}, cold=9)
        its = self.made.return_value
        self.assertEqual((its.host, its.postgres, its.memcached), ('10.0.0.7', 25000, 26000))
        its.start.assert_called_once_with()

    def test_a_start_that_failed_leaves_nothing_running(self):
        self.made.return_value.start.side_effect = database.Missing('no room')
        with self.assertRaises(database.Missing):
            self.set.answer('{"call": "start", "more": {}, "cold": 9}')
        self.made.return_value.stop.assert_called_once_with()

    def test_no_other_call_than_the_named_ones_is_made(self):
        self.set.answer('{"call": "start", "more": {}, "cold": 9}')
        with self.assertRaises(ValueError):
            self.set.answer('{"call": "run", "name": "initdb"}')
        self.made.return_value.run.assert_not_called()


if __name__ == '__main__':
    unittest.main()
