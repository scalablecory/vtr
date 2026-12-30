#!/usr/bin/env python3
"""What the databases' machine decides by itself (../machine.py), how its console is read
(../control.py), and that no other image than Ubuntu's named one is used (../make_disk.py).
No machine runs.

Usage: machine_test.py
"""
import hashlib
import os
import pathlib
import sys
import tempfile
import unittest

sys.path[:0] = [os.path.dirname(os.path.dirname(os.path.abspath(__file__)))]
import control  # noqa: E402
import machine  # noqa: E402
import make_disk  # noqa: E402


def disk(path, **more):
    return {'path': path, 'type': 'disk', 'fstype': None, 'pttype': None, 'ro': False, **more}


SYSTEM = disk('/dev/sda', pttype='gpt', children=[{'path': '/dev/sda1', 'type': 'part'}])


class BlankDisk(unittest.TestCase):
    def test_it_is_the_one_with_nothing_on_it(self):
        self.assertEqual(machine.blank_disk([SYSTEM, disk('/dev/sdb')]), '/dev/sdb')

    def test_a_disk_that_has_something_is_never_taken(self):
        for what in ({'fstype': 'ext4'}, {'pttype': 'dos'}, {'ro': True}, {'type': 'rom'},
                     {'children': [{'path': '/dev/sdb1', 'type': 'part'}]}):
            with self.subTest(what=what):
                self.assertIsNone(machine.blank_disk([SYSTEM, disk('/dev/sdb', **what)]))

    def test_of_two_none_is_taken(self):
        self.assertIsNone(machine.blank_disk([disk('/dev/sdb'), disk('/dev/sdc')]))


class Address(unittest.TestCase):
    def test_it_has_the_subnet_that_is_let_in(self):
        def link(*addresses):
            return {'addr_info': [dict(zip(('family', 'local', 'prefixlen', 'scope'), one))
                                  for one in addresses]}
        own = machine.own_address([{}, link(('inet', '127.0.0.1', 8, 'host')),
                                   link(('inet', '172.26.83.107', 20, 'global'))])
        self.assertEqual((str(own.ip), str(own.network)), ('172.26.83.107', '172.26.80.0/20'))
        self.assertIsNone(machine.own_address([link(('inet', '127.0.0.1', 8, 'host'))]))


class Watch(unittest.TestCase):
    def ended_at(self, controlled):
        """When it ends, with `controlled` saying at each second whether somebody is there."""
        now = [0]

        def pause(seconds):
            now[0] += seconds
            self.assertLess(now[0], 10_000)
        machine.watch(lambda: controlled(now[0]), lambda: now[0], pause)
        return now[0]

    def test_it_ends_ten_minutes_after_the_last_connection(self):
        self.assertEqual(self.ended_at(lambda _: False), 600)
        self.assertEqual(self.ended_at(lambda now: now <= 2000), 2600)

    def test_a_connection_that_comes_again_in_time_keeps_it(self):
        self.assertEqual(self.ended_at(lambda now: now <= 100 or 690 <= now <= 700), 1300)


class Console(unittest.TestCase):
    def test_the_key_and_the_address_are_read(self):
        said = control.told('BdsDxe: starting\r\ndatabases: kernel 6.8, 2 cores\r\n'
                            'databases: key ssh-ed25519 AAAA\r\ndatabases: address 172.26.80.9\r\n')
        self.assertEqual((said['key'], said['address']), ('ssh-ed25519 AAAA', '172.26.80.9'))

    def test_a_line_that_has_not_come_whole_is_not_read(self):
        for said in ('databases: key ssh-ed25519 AAAA\r\ndatabases: address 172.2', ''):
            self.assertNotIn('address', control.told(said))

    def test_a_machine_that_ended_or_has_no_address_is_no_wait(self):
        for said, ended in (('databases: no address in 60 s\n', False), ('', True)):
            with self.subTest(said=said), self.assertRaises(control.Lost):
                control.wait_for(lambda: said, 1000, lambda: ended)


class Fetch(unittest.TestCase):
    def test_other_content_than_the_named_one_is_not_kept(self):
        with tempfile.TemporaryDirectory(prefix='machine-test-') as folder:
            there = pathlib.Path(folder, 'there', 'image')
            there.parent.mkdir()
            there.write_bytes(b'other')
            with self.assertRaises(make_disk.Failed):
                make_disk.fetch(folder, there.as_uri(), hashlib.sha256(b'named').hexdigest())
            self.assertEqual(os.listdir(folder), ['there'])
            there.write_bytes(b'named')
            pathlib.Path(folder, 'image').write_bytes(b'an old one')
            name = make_disk.fetch(folder, there.as_uri(), hashlib.sha256(b'named').hexdigest())
            self.assertEqual(pathlib.Path(name).read_bytes(), b'named')


if __name__ == '__main__':
    unittest.main()
