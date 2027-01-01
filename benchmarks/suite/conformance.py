#!/usr/bin/env python3
"""Whether a server of the shop does what contract.md says. One that does not is not measured.

  conformance.py [--part shop|techempower] [--over WAY,..] [--only TEXT]
                 [--databases MACHINE] [--built-elsewhere] SERVER [ARG...]

Starts PostgreSQL and memcached (database.py), then SERVER with the arguments that the contract
names, asks every call, and stops all three. ARGs are for the server; without --connections among
them it gets 20 to PostgreSQL. What an answer has to be comes from the database, by
queries of this file's own. What the server sent to PostgreSQL is read from its log. The contract
has two parts, the shop and TechEmpower's tests (techempower.md), and --part asks for one alone.
--without h2c,h2,h3,/cached-queries,/fortunes, or some of them, is for a server that does not have
them yet: the result says so, and the exit status is 3. Without h2c it is given no port for that.

A program of this checkout's build/PRESET or of servers/build.py that was made from other sources
than those that are there now is refused (built.py), and so is one of which nothing is known.
--built-elsewhere takes any program, and the last line says when this checkout would build it anew.

It does so over each version of HTTP, with fresh data for each: http1, https (HTTP/1.1 by TLS), h2c
(HTTP/2 without), h2 and h3. --over names fewer, --only the cases with TEXT in their name. What does
not depend on the version, as what the server does when a database is away, is asked over http1
alone. The client is curl (asking.py); a version that it does not speak is told as not run, and the
exit status is then 3 and not 0. It is 3 too when a case was skipped. A run that ends before it can
say either keeps its output and the logs, and names the folder (kept_output.py).

Put no load on the server that it starts: its relays before the databases make answers slow
(asking.py). `database.py` starts both databases without them. With --databases MACHINE both are in
a virtual machine of their own (machine/README.md) and nothing is before them.

A SERVER that ends in .exe is one for Windows and runs there (beside.py). What Windows does not show
is skipped. The cases over one way take ports of that computer by the thousand, which it gives back
two minutes later: before each way this waits while too many are taken (on_windows.ports).
"""
import base64
import concurrent.futures
import contextlib
import datetime
import email.utils
import hashlib
import http.client
import json
import os
import re
import select
import shutil
import signal
import socket
import ssl
import struct
import subprocess
import sys
import time
import unittest

import asking
import beside
import built
import database
import kept_output
import on_windows
import processors
import programs
import techempower
import warmed

sys.path.insert(1, os.path.join(database.HERE, 'machine'))
import place  # noqa: E402
import wire  # noqa: E402

LARGEST = 2**53 - 1
ROUNDS = 3  # of password hashes, at most

shop = None  # the running Shop
without = ()  # what the server does not have, as --without names it
# PostgreSQL's settings for the cases alone; suite.py refuses a measured start that has one. The
# statements are logged as they arrive, with their names. The log of changes is written when
# somebody waits for that, not five times a second.
OF_THE_CASES = {'log_statement': 'all', 'log_line_prefix': '%c|', 'wal_writer_delay': '10s'}


class Shop:
    """The three programs. `way` is one of asking.WAYS. In WSL a relay is before each database;
    those in a machine of their own are called by the server itself (wire.py)."""
    settings = ('--connections', '20')  # of a server whose command has no --connections
    environment = {}  # more for the server's own
    lacks_rows = False  # at the server's start, 50 of those that it may keep then
    processors_there = None  # on Windows, by its numbers; None: as many as this program has
    key = None  # the server's, a file's name
    relays = ()  # before PostgreSQL and memcached; none: the server calls those themselves

    def __init__(self, command, way='http1', settings=None):
        """`settings` are PostgreSQL's, beside the suite's own."""
        self.data = place.here({**(settings or {}), **OF_THE_CASES})
        self.command, self.way = command, way
        self.on_windows = command[0].endswith('.exe')
        self.server = None
        its = place.of(self.on_windows)
        self.relay, self.cache_relay = self.relays = [
            wire.Wire(its.way, port) if its else asking.Relay(port)
            for port in (self.data.postgres, self.data.memcached)]
        self.port, self.safe_port = database.free_port(), database.free_port()
        self.clear_port = database.free_port()
        self.certificate = os.path.join(self.data.sockets, 'server.pem')
        self.home = os.path.join(self.data.sockets, 'home')

    def certify(self, key):
        """A new key, and the certificate that goes with it."""
        subprocess.run(
            ['openssl', 'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256',
             '-nodes', '-keyout', key, '-out', self.certificate, '-days', '2', '-subj', '/CN=shop',
             '-addext', 'subjectAltName=IP:127.0.0.1'], check=True, capture_output=True)

    def start(self):
        self.data.start()
        if self.lacks_rows:
            self.data.sql('create table late as select * from cachedworld where id <= 50;'
                          ' delete from cachedworld where id <= 50')
        environment = {**built.environment(self.command[0]), **self.environment}
        shutil.rmtree(self.home, ignore_errors=True)  # an earlier run's
        os.mkdir(self.home)
        path = os.path.join(self.data.sockets, 'server.log')
        self.key = key = self.key_file()
        self.certify(key)
        ports = self.ports()
        with open(path, 'wb') as log:
            if self.on_windows:
                http, clear, safe = '{http}', '{clear}', '{safe}'
                files = beside.path(self.certificate), beside.path(key)
            else:
                http, clear, safe = ('127.0.0.1:%d' % port for port in
                                     (self.port, self.clear_port, self.safe_port))
                files = self.certificate, key
            command = [*self.command, '--listen', http,
                       *self.data.for_a_server(*(relay.port for relay in self.relays)),
                       *(() if '--connections' in self.command else self.settings),
                       '--listen-tls', safe,
                       '--certificate', files[0], '--key', files[1]]
            if 'h2c' not in without:
                command += ['--listen-h2c', clear]
            if self.on_windows:
                try:
                    self.server = beside.Server(command, ports, log, environment,
                                                self.processors_there)
                except OSError as why:
                    raise database.Missing('the server was not started: %s' % why) from why
            else:
                self.server = subprocess.Popen(
                    command, stdin=subprocess.DEVNULL, stdout=log, stderr=log,
                    env=database.environment_for(command[0], {**environment, 'HOME': self.home}),
                    preexec_fn=database.ends_with_us(signal.SIGKILL))
                for relay in self.relays:
                    relay.pid = self.server.pid
        for _ in range(600):
            if self.server.poll() is not None:
                break
            if self.listens():
                if not self.on_windows:
                    processors.keep(self.server.pid, os.sched_getaffinity(0))
                if self.lacks_rows:
                    self.data.sql('insert into cachedworld select * from late; drop table late')
                return
            time.sleep(0.05)
        if self.on_windows and self.server.poll() is None:
            # The suite keeps the first line alone.
            raise database.Missing('after 30 s the server still runs, and does not listen as asked'
                                   ' (%s): %s; its output is in %s'
                                   % (self.way, self.server.heard(), path))
        with open(path, encoding='utf-8', errors='replace') as f:
            said = f.read().strip().splitlines()[-1:]
        who = [] if self.on_windows else [
            line for line in subprocess.run(['ss', '-Hanptu'], capture_output=True, text=True,
                                            check=False).stdout.splitlines()
            if any(':%d ' % port in line for port in ports)]
        raise database.Missing('\n  '.join([
            'the server did not start, or does not listen at all of its ports %s; its output is in'
            ' %s, and ends:' % (ports, path), *said, 'at these ports are:', *who]))

    def key_file(self):
        """Where the key goes. To Windows a file in WSL is everybody's, and vtr's shop takes no key
        that others can read: there it is on its disk, for the user alone, until the server ends."""
        if not self.on_windows:
            return os.path.join(self.data.sockets, 'server.key')
        whose = hashlib.sha256(self.data.sockets.encode()).hexdigest()[:12]
        name = os.path.join(programs.folder_on_windows(), 'server-%s.key' % whose)
        beside.for_the_user_alone(name)
        return name

    def ports(self):
        """For TCP. On Windows what is beside the server has one for each {name} of a port."""
        if 'h2c' in without and not self.on_windows:
            return self.port, self.safe_port
        return self.port, self.clear_port, self.safe_port

    @staticmethod
    def is_taken(kind, port):
        """Whether a program of this computer has the port."""
        with socket.socket(type=kind) as probe:
            probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, kind == socket.SOCK_STREAM)
            try:
                probe.bind(('127.0.0.1', port))
            except OSError:
                return True
            return False

    def listens(self):
        """At every port: they do not open at one moment, and MsQuic has started its threads when
        the last one is there, the UDP port. A server without HTTP/3 is asked over the others."""
        if self.on_windows:
            return self.server.http3 or (self.server.http3 is False and self.way != 'h3')
        with contextlib.suppress(OSError, http.client.HTTPException):
            for port in self.ports():
                socket.create_connection(('127.0.0.1', port), 1).close()
            # QEMU takes connections to a machine before that listens, and closes them.
            with contextlib.closing(http.client.HTTPConnection('127.0.0.1', self.port,
                                                               timeout=2)) as line:
                line.request('GET', '/')
                line.getresponse().read()
            # A machine beside this one has no port here, and has answered: its ports open at once.
            if 'h3' in without or not self.is_taken(socket.SOCK_STREAM, self.safe_port):
                return True
            for _ in range(40):
                if self.is_taken(socket.SOCK_DGRAM, self.safe_port):
                    return True
                time.sleep(0.05)
            return self.way != 'h3'
        return False

    def computed(self):
        """What the server computed so far, for a comparison: ticks of 10 ms (proc(5), utime and
        stime), or cycles on Windows."""
        if self.on_windows:
            return self.server.computed()
        with open('/proc/%d/stat' % self.server.pid, encoding='ascii') as f:
            return sum(map(int, f.read().rpartition(')')[2].split()[11:13]))

    def stop(self):
        # One on Windows has a program beside it, which ends here too.
        if self.server is not None and (self.on_windows or self.server.poll() is None):
            self.server.kill()
            self.server.wait()
        if self.on_windows and self.key:
            with contextlib.suppress(FileNotFoundError):
                os.remove(self.key)
        for relay in self.relays:
            relay.close()
        self.data.stop()

    def ask(self, method, path, token=None, body=None, head=None):
        """One request on a connection of its own. `body` is bytes, or what json can write."""
        head = dict(head or {})
        if token is not None:
            head['Authorization'] = 'Bearer ' + token
        if body is not None:
            head.setdefault('Content-Type', 'application/json')
            if not isinstance(body, bytes):
                body = json.dumps(body).encode()
        return asking.ask(self.way, self, method, path, head, body)

    def rows(self, query):
        """The rows of a query, each a dict in the order of its columns."""
        return json.loads(self.data.sql(
            "select coalesce(json_agg(row_to_json(q)), '[]') from (%s) q" % query))

    def session_row(self, token):
        return self.rows('select customer_id, extract(epoch from expires_at) as until'
                         " from sessions where token_hash = '%s'" % bytea(token))

    def add_session(self, token, customer, left):
        self.data.sql("insert into sessions values ('%s', %d, now() + interval '%s')"
                      % (bytea(token), customer, left))

    def memcached(self, command):
        """The first line of its answer, and the value behind it if there is one."""
        with socket.create_connection(('127.0.0.1', self.data.memcached), 5) as line:
            line.sendall(command)
            with line.makefile('rb') as reply:
                first = reply.readline().split()
                value = reply.read(int(first[3])) if first[0] == b'VALUE' else None
                return first, value

    def cached(self, token):
        """The value that memcached holds for a token, or None."""
        return self.memcached(b'get %s\r\n' % key_of(token))[1]


def made_token(words):
    digest = hashlib.sha256(words.encode()).digest()
    return base64.urlsafe_b64encode(digest).rstrip(b'=').decode()


def token_of(customer):
    return made_token('bench-session-%d' % customer)


def cold_token_of(customer):
    return made_token('bench-cold-%d' % customer)


def bytea(token):
    return '\\x' + hashlib.sha256(token.encode()).hexdigest()


def key_of(token):
    return b'session:' + hashlib.sha256(token.encode()).hexdigest().encode()


def written(value):
    """The one way in which the contract has it as bytes."""
    return json.dumps(value, ensure_ascii=False, separators=(',', ':')).encode()


class Case(unittest.TestCase):
    maxDiff = 3000
    shop = property(lambda self: shop)  # for the cases of another file

    def expect(self, answer, status, value=None):
        """The answer is this, to the byte; without a value it has no body."""
        body = b'' if value is None else written(value)
        self.assertEqual((answer.status, answer.body.decode('utf-8', 'replace')),
                         (status, body.decode()))
        self.assertIsNotNone(email.utils.parsedate_to_datetime(answer.head['Date']))
        self.assertIsNone(answer.head['Content-Encoding'])
        if value is not None:
            self.assertIn(answer.head['Content-Type'].lower().replace(' ', ''),
                          ('application/json', 'application/json;charset=utf-8'))

    def refused(self, status, word, *request, **more):
        with self.subTest(request=request, more=str(more)[:200]):
            answer = shop.ask(*request, **more)
            self.expect(answer, status, {'error': word})
            if word == 'not_signed_in':
                self.assertEqual(answer.head['WWW-Authenticate'], 'Bearer')

    def until(self, seconds, holds):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if holds():
                return
            time.sleep(0.2)
        self.fail('not in %d seconds' % seconds)

    def login(self, customer):
        answer = shop.ask('POST', '/login', body={'email': 'customer%d@shop.test' % customer,
                                                  'password': 'password-%d' % (customer % 10)})
        self.assertEqual(answer.status, 200, answer.body)
        return answer.json()['token'], answer


class Accounts(Case):
    def test_login_gives_a_token_of_which_only_the_hash_is_kept(self):
        before = time.time()
        token, answer = self.login(20)
        self.assertRegex(token, r'\A[A-Za-z0-9_-]{43}\Z')
        expires = answer.json()['expires_at']
        self.assertRegex(expires, r'\A\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ\Z')
        self.expect(answer, 200, {'token': token, 'expires_at': expires})
        until = datetime.datetime.fromisoformat(expires).timestamp()
        self.assertAlmostEqual(until, before + 30 * 86400, delta=60)
        self.assertEqual(shop.session_row(token), [{'customer_id': 20, 'until': until}])
        name, address = "Zoë O'Neil 20", 'customer20@shop.test'
        self.assertEqual(shop.cached(token).decode(), '20\n%d\n%s\n%s' % (until, address, name))
        self.expect(shop.ask('GET', '/me', token), 200, {'id': 20, 'name': name, 'email': address})
        self.assertNotEqual(self.login(20)[0], token)

    def test_a_wrong_password_and_an_unknown_email_cost_and_say_the_same(self):
        wrong, nobody = self.costs(lambda: self.wrong('customer1@shop.test', 'password-2'),
                                   lambda: self.wrong('nobody@shop.test', 'password-1'))
        self.assertGreater(nobody, wrong / 2)
        self.assertGreater(wrong, nobody / 2)
        self.wrong('CUSTOMER1@shop.test', 'password-1')

    def wrong(self, address, password):
        self.refused(401, 'wrong_email_or_password', 'POST', '/login',
                     body={'email': address, 'password': password})

    @staticmethod
    def costs(*calls):
        """What the server computed for five of each, the least of four times by turns. Other
        programs do not make that much longer, but .NET compiles its methods anew beside the first
        calls: ten sign-ins took it 423 to 831 million cycles, and 413 to 480 without that
        (Windows, 2026-12-30)."""
        seen = [[] for _ in calls]
        for _ in range(4):
            for call, its in zip(calls, seen):
                start = shop.computed()
                for _ in range(5):
                    call()
                its.append(shop.computed() - start)
        print(*seen, end=' ... ')
        return map(min, seen)

    def test_a_right_password_is_hashed_each_time(self):
        self.login(22)  # a server that remembers has it from here on
        wrong, right = self.costs(lambda: self.wrong('customer22@shop.test', 'password-3'),
                                  lambda: self.login(22))
        self.assertGreater(right, wrong / 2)

    def test_an_empty_password_is_a_wrong_one(self):
        self.wrong('customer1@shop.test', '')
        self.wrong('nobody@shop.test', '')

    def test_login_refuses_what_is_not_its_json(self):
        for body in (b'', b'{', b'[]', b'null', b'"a"', b'{}', b'{"email":"customer1@shop.test"}',
                     b'{"password":"password-1"}', b'{"email":1,"password":"password-1"}',
                     b'["customer1@shop.test","password-1"]',
                     b'{"email":null,"password":"password-1"}',
                     b'{"Email":"customer1@shop.test","password":"password-1"}',
                     b'{"email":"customer1@shop.test","password":"password-1"} x',
                     b'{"email":"\xff","password":"password-1"}',
                     json.dumps({'email': 'customer1@shop.test\0', 'password': 'x'}).encode()):
            self.refused(400, 'bad_request', 'POST', '/login', body=body)
        good = b'{"more":[1],"password":"password-1","email":"customer1@shop.test"}'
        self.assertEqual(shop.ask('POST', '/login', body=good).status, 200)

    def test_logout_ends_this_token_everywhere(self):
        token, other = self.login(21)[0], self.login(21)[0]
        self.assertIsNotNone(shop.cached(token))
        self.expect(shop.ask('POST', '/logout', token), 204)
        self.assertIsNone(shop.cached(token))
        self.assertEqual(shop.session_row(token), [])
        self.refused(401, 'not_signed_in', 'GET', '/me', token)
        self.assertEqual(shop.ask('GET', '/me', other).status, 200)

    def test_every_call_looks_at_the_token_first(self):
        expired = made_token('expired')
        shop.add_session(expired, 1, '-1 hour')
        good = token_of(3)
        self.assertEqual(shop.ask('GET', '/me', good).status, 200)
        for method, path, body in (
                ('POST', '/logout', None), ('GET', '/me', None), ('GET', '/products', None),
                ('GET', '/products/abc', None), ('POST', '/orders', b'{'), ('GET', '/orders', None),
                ('GET', '/orders/1', None)):
            for value in (None, '', 'Bearer', 'Bearer ', 'Basic ' + good, good,
                          'Bearer ' + good[1:], 'Bearer ' + good + 'A', 'Bearer ' + expired):
                head = {} if value is None else {'Authorization': value}
                if value == 'Bearer ' and shop.way not in ('http1', 'https'):
                    # From HTTP/2 on, a value that ends with a space is malformed, and a
                    # server may end its stream (RFC 9113 8.2.1, RFC 9114 4.2 and 4.1.2).
                    try:
                        shop.ask(method, path, body=body, head=head)
                    except asking.NoAnswer as why:
                        self.assertIn('stream', str(why))
                        continue
                self.refused(401, 'not_signed_in', method, path, body=body, head=head)

    def test_other_paths_are_not_found_with_or_without_a_token(self):
        good = token_of(3)
        for path in ('/nothing', '/me/x', '/orders/1/lines'):
            for token in (good, None, good[1:]):
                self.refused(404, 'not_found', 'GET', path, token)


class Cache(Case):
    def test_postgresql_is_asked_for_a_token_once(self):
        token = cold_token_of(30)
        me = {'id': 30, 'name': "Zoë O'Neil 30", 'email': 'customer30@shop.test'}
        self.assertIsNone(shop.cached(token))
        self.expect(shop.ask('GET', '/me', token), 200, me)
        self.assertEqual(shop.cached(token).decode(),
                         "30\n4102444800\ncustomer30@shop.test\nZoë O'Neil 30")
        shop.data.sql("delete from sessions where token_hash = '%s'" % bytea(token))
        self.expect(shop.ask('GET', '/me', token), 200, me)
        shop.memcached(b'delete %s\r\n' % key_of(token))
        self.refused(401, 'not_signed_in', 'GET', '/me', token)
        # A look-up can keep an empty place for who fills it (decision 0288), and it is given back
        # by a command for which nobody waits. By itself it goes after 10 seconds.
        self.assertIn(shop.cached(token), (None, b''))
        self.until(2, lambda: shop.cached(token) is None)

    def test_a_value_is_kept_150_to_300_seconds_or_until_the_token_expires(self):
        def kept(token):
            self.assertEqual(shop.ask('GET', '/me', token).status, 200)
            first, _ = shop.memcached(b'mg %s t\r\n' % key_of(token))
            return int(first[1][1:])
        short = made_token('ends soon')
        shop.add_session(short, 31, '100 seconds')
        self.assertAlmostEqual(kept(short), 100, delta=3)
        # Of 30 drawn numbers one is below 200, and one above 250, but for once in 100,000 tests.
        times = [kept(made_token('bench-cold-%d' % n)) for n in range(5001, 5031)]
        self.assertGreater(min(times), 146)
        self.assertLess(min(times), 200)
        self.assertGreater(max(times), 250)
        self.assertLessEqual(max(times), 300)

    def test_what_another_server_put_there_is_good_until_its_time(self):
        # A machine of its own has its own clock: one in QEMU was 0.9 to 1.2 s behind this one.
        for left, status in ((100, 200), (-5, 401)):
            token = made_token('of another server, %d' % left)
            value = b'7\n%d\nx@y\nA "B" \\ C' % (time.time() + left)
            shop.memcached(b'set %s 0 300 %d\r\n%s\r\n' % (key_of(token), len(value), value))
            answer = shop.ask('GET', '/me', token)
            self.assertEqual(answer.status, status)
            if status == 200:
                self.expect(answer, 200, {'id': 7, 'name': 'A "B" \\ C', 'email': 'x@y'})


class Products(Case):
    def page(self, category, after):
        rows = shop.rows('select id, name, price_cents, stock from products where category = %d'
                         ' and id > %d order by id limit 20' % (category, after))
        return {'products': rows, 'next': rows[-1]['id'] if len(rows) == 20 else None}

    def test_pages(self):
        token = token_of(40)
        for category in (1, 2, 3, 4, 10):
            self.expect(shop.ask('GET', '/products?category=%d' % category, token), 200,
                        self.page(category, 0))
        after, seen = 0, 0
        while after is not None:
            page = self.page(20, after)
            self.expect(shop.ask('GET', '/products?after=%d&category=20' % after, token), 200, page)
            after, seen = page['next'], seen + len(page['products'])
        self.assertEqual(seen, 500)
        self.expect(shop.ask('GET', '/products?category=1&after=9941', token), 200,
                    self.page(1, 9941))
        for query in ('category=21', 'category=2147483647', 'category=1&after=%d' % LARGEST):
            self.expect(shop.ask('GET', '/products?' + query, token), 200,
                        {'products': [], 'next': None})

    def test_pages_refuse_other_queries(self):
        for query in ('', '?after=0', '?category=', '?category=x', '?category=0', '?category=-1',
                      '?category=2147483648', '?category=1.5', '?category=1&after=x',
                      '?category=1&after=-1', '?category=1&after=%d' % (LARGEST + 1),
                      '?category=1&category=1', '?category=1&after=1&after=2'):
            self.refused(400, 'bad_request', 'GET', '/products' + query, token_of(40))

    def test_one_product(self):
        token = token_of(41)
        for number in (*range(1, 11), 9999, 10000):
            (row,) = shop.rows('select id, name, description, price_cents, stock from products'
                               ' where id = %d' % number)
            self.expect(shop.ask('GET', '/products/%d' % number, token), 200, row)
        for number in (10001, LARGEST):
            self.refused(404, 'not_found', 'GET', '/products/%d' % number, token)
        for number in ('0', '-1', 'x', '1.5', str(LARGEST + 1), '9' * 30):
            self.refused(400, 'bad_request', 'GET', '/products/' + number, token)

    def test_what_the_database_changes_is_read_at_once(self):
        """Of what the server reads from there nobody keeps a copy, not even for a second."""
        token = token_of(42)
        one = 'select id, name, description, price_cents, stock from products where id = 60'
        (row,) = shop.rows('select category from products where id = 60')
        page = '/products?category=%d&after=59' % row['category']
        for price in (1234567, 1234568):
            shop.data.sql('update products set price_cents = %d where id = 60' % price)
            for _ in range(2):
                self.expect(shop.ask('GET', '/products/60', token), 200, shop.rows(one)[0])
                self.expect(shop.ask('GET', page, token), 200, self.page(row['category'], 59))
        (order,) = shop.rows('select id from orders where customer_id = 42 order by id limit 1')
        for total in (7654321, 7654322):
            shop.data.sql('update orders set total_cents = %d where id = %d' % (total, order['id']))
            for _ in range(2):
                answer = shop.ask('GET', '/orders/%d' % order['id'], token)
                self.assertEqual(answer.json()['total_cents'], total)
                listed = shop.ask('GET', '/orders', token).json()['orders']
                self.assertIn((order['id'], total),
                              [(each['id'], each['total_cents']) for each in listed])

    def test_control_characters_are_escaped(self):
        name = 'a' + ''.join(map(chr, range(1, 32)))
        shop.data.sql("insert into products overriding system value values (20001, 900, %s, 'd', 1,"
                      ' 1)' % '||'.join('chr(%d)' % ord(c) for c in name))
        self.assertEqual(shop.ask('GET', '/products/20001', token_of(41)).json()['name'], name)


class Orders(Case):
    def order(self, number):
        """As the database has it, in the form of call 8."""
        (order,) = shop.rows(
            "select id, to_char(placed_at at time zone 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')"
            ' as placed_at, total_cents from orders where id = %d' % number)
        order['lines'] = shop.rows(
            'select l.product_id, p.name, l.quantity, l.price_cents from order_lines l join'
            ' products p on p.id = l.product_id where l.order_id = %d order by 1' % number)
        return order

    def stock(self, *products):
        return [row['stock'] for row in shop.rows(
            "select stock from products where id = any('{%s}') order by id"
            % ','.join(map(str, products)))]

    def place(self, customer, *lines):
        return shop.ask('POST', '/orders', token_of(customer), {'lines': [
            {'product_id': product, 'quantity': quantity} for product, quantity in lines]})

    def test_an_order_is_kept_and_its_stock_taken(self):
        before = time.time()
        stock = self.stock(101, 102, 103)
        answer = self.place(50, (103, 1), (101, 100), (102, 7))
        number = answer.json()['id']
        order = self.order(number)
        self.expect(answer, 201, order)
        self.assertEqual(answer.head['Location'], '/orders/%d' % number)
        self.assertEqual([(line['product_id'], line['quantity']) for line in order['lines']],
                         [(101, 100), (102, 7), (103, 1)])
        self.assertEqual(order['total_cents'],
                         sum(line['quantity'] * line['price_cents'] for line in order['lines']))
        placed = datetime.datetime.fromisoformat(order['placed_at']).timestamp()
        self.assertAlmostEqual(placed, before, delta=5)
        self.assertEqual(self.stock(101, 102, 103), [stock[0] - 100, stock[1] - 7, stock[2] - 1])
        self.expect(shop.ask('GET', '/orders/%d' % number, token_of(50)), 200, order)
        ten = self.place(50, *((product, 100) for product in range(120, 110, -1)))
        self.expect(ten, 201, self.order(ten.json()['id']))

    def test_the_newest_twenty_orders(self):
        numbers = [self.place(51, (n, 1)).json()['id'] for n in range(1, 19)]
        rows = shop.rows('select id, null as placed_at, total_cents from orders where'
                         ' customer_id = 51 order by id desc limit 20')
        self.assertEqual([row['id'] for row in rows][:18], numbers[::-1])
        for row in rows:
            row['placed_at'] = self.order(row['id'])['placed_at']
        self.expect(shop.ask('GET', '/orders', token_of(51)), 200, {'orders': rows})
        shop.data.sql("insert into customers (email, name, password_line) values ('n', 'n', '')")
        (new,) = shop.rows("select id from customers where email = 'n'")
        shop.add_session(made_token('new'), new['id'], '1 hour')
        self.expect(shop.ask('GET', '/orders', made_token('new')), 200, {'orders': []})

    def test_an_order_is_its_customers_alone(self):
        self.expect(shop.ask('GET', '/orders/52', token_of(52)), 200, self.order(52))
        for number in (53, 60000000, LARGEST):
            self.refused(404, 'not_found', 'GET', '/orders/%d' % number, token_of(52))
        for number in ('0', '-1', 'x', str(LARGEST + 1)):
            self.refused(400, 'bad_request', 'GET', '/orders/' + number, token_of(52))

    def test_what_is_not_available_changes_nothing(self):
        shop.data.sql('update products set stock = 5 where id = 201')
        stock = self.stock(200, 201, 202)
        for bad in ((10000, 1), (10001, 1), (LARGEST, 1), (201, 6)):
            with self.subTest(bad=bad):
                self.expect(self.place(53, (200, 1), bad, (202, 1)), 409,
                            {'error': 'not_available'})
        self.assertEqual(self.stock(200, 201, 202), stock)
        self.assertEqual(len(shop.rows('select 1 from orders where customer_id = 53')), 20)
        self.assertEqual(self.place(53, (201, 5)).status, 201)
        self.assertEqual(self.stock(201), [0])

    def test_orders_refuse_what_is_not_their_json(self):
        good = {'product_id': 5, 'quantity': 1}
        bad = [{}, {'lines': None}, {'lines': []}, {'lines': good}, {'lines': [None]},
               {'lines': [[1, 1]]}, [[good]],
               {'lines': [good, good]}, {'lines': [5]},
               {'lines': [{'product_id': n, 'quantity': 1} for n in range(1, 12)]}]
        for member, values in (('product_id', (0, -1, LARGEST + 1, 10**30, 1.5, '5', None)),
                               ('quantity', (0, -1, 101, 2**32 + 1, 1.5, '1', None))):
            bad += [{'lines': [{**good, member: value}]} for value in values]
            bad.append({'lines': [{key: good[key] for key in good if key != member}]})
        for body in bad:
            self.refused(400, 'bad_request', 'POST', '/orders', token_of(54), body)
        self.assertEqual(len(shop.rows('select 1 from orders where customer_id = 54')), 20)

    def test_a_body_over_16_kib_is_too_large(self):
        good = b'{"lines":[{"product_id":5,"quantity":1}]}'
        self.assertEqual(shop.ask('POST', '/orders', token_of(55), good.ljust(16384)).status, 201)
        self.refused(413, 'too_large', 'POST', '/orders', token_of(55), good.ljust(16385))

    def test_orders_at_once_take_each_piece_once_and_none_waits_for_ever(self):
        shop.data.sql('update products set stock = 60 where id between 301 and 303')

        def one(n):
            lines = [(301, 1), (302, 1), (303, 1)]
            return self.place(60 + n % 8, *(lines if n % 2 else lines[::-1])).status
        with concurrent.futures.ThreadPoolExecutor(8) as pool:
            answers = list(pool.map(one, range(80)))
        self.assertEqual((answers.count(201), answers.count(409)), (60, 20))
        self.assertEqual(self.stock(301, 302, 303), [0, 0, 0])


class Database(Case):
    def test_only_the_contracts_statements_are_sent_and_all_are_prepared(self):
        with open(os.path.join(database.HERE, 'contract.md'), encoding='utf-8') as f:
            blocks = re.findall(r'```sql\n(.*?)```', f.read(), re.S)

        def plain(sql):
            return ' '.join(sql.replace(';', ' ').split())
        named = {name: plain(text) for block in blocks[1:] for name, text in re.findall(
            r'^-- (lock|take|place|\w+(?= \(call)).*\n((?:(?!--|commit;).*\n)+)', block, re.M)}
        self.assertEqual(len(named), 11)
        names = {text: name for name, text in named.items()}
        begun = shop.data.log_size()
        token, _ = self.login(70)
        for _ in range(2):
            for path in ('/products?category=1', '/products/1', '/orders', '/orders/70'):
                self.assertEqual(shop.ask('GET', path, token_of(70)).status, 200)
            self.assertEqual(self.place_one(), 201)
        shop.ask('GET', '/me', cold_token_of(70))
        shop.ask('POST', '/logout', token)
        text = shop.data.log_from(begun)
        by_session = {}
        for session, how, sql in asking.statements(text):
            ends = re.match(r'(begin|commit)\b', sql, re.I)
            if not ends:
                self.assertIn(sql, names)
                self.assertRegex(how, r'execute (?!<unnamed>)')
            by_session.setdefault(session, []).append(ends[1].lower() if ends else names[sql])
        seen = [' '.join(some) for some in by_session.values()]
        self.assertEqual(set(named) - set(' '.join(seen).split()), set())
        # Two orders were placed, and nothing else is a transaction.
        for words in ('begin lock take place commit', 'lock', 'begin'):
            self.assertEqual(sum(some.count(words) for some in seen), 2, seen)

    def test_what_was_answered_is_on_the_disk(self):
        """However a session came to its synchronous_commit, which nobody else can read."""
        for what, status in ((self.place_one, 201), (lambda: self.login(72)[1].status, 200)):
            late = 0
            for _ in range(20):
                self.assertEqual(what(), status)
                late += shop.data.sql('select pg_current_wal_insert_lsn() >'
                                      ' pg_current_wal_flush_lsn()') == 't\n'
            self.assertLessEqual(late, 2)  # PostgreSQL's own work can come between

    def place_one(self):
        return shop.ask('POST', '/orders', token_of(70),
                        {'lines': [{'product_id': 5, 'quantity': 1}]}).status

    def test_counters(self):
        counters = shop.ask('GET', '/counters')
        self.expect(counters, 200, counters.json())
        value = counters.json()
        self.assertEqual([name for name in value if name != 'machine'],
                         ['postgres', 'memcached', 'busy_ns'])
        if 'machine' in value:  # of a server without an operating system, which may tell it
            self.assertEqual(len(value['machine']['cores']), len(value['busy_ns']))
        for client in ('postgres', 'memcached'):
            self.assertEqual(list(value[client]), ['open', 'behind', 'waited', 'waited_ns'])
        self.assertIsInstance(value['postgres']['waited_ns'], int)
        for busy, elapsed in value['busy_ns']:  # of a server without an operating system
            self.assertTrue(0 < busy <= elapsed == value['busy_ns'][0][1], value['busy_ns'])
        for _ in range(5):  # what one call sends together is not behind another call's
            self.assertEqual(self.place_one(), 201)
        after = shop.ask('GET', '/counters').json()
        self.assertEqual(after['postgres']['behind'], value['postgres']['behind'])

    def test_no_call_waits_for_postgresql_more_often_than_it_has_to(self):
        def comes_and_goes(_):
            token, _ = self.login(71)
            self.assertLess(shop.ask('POST', '/logout', token).status, 300)

        def places(number):  # pieces that no other call wants just then
            line = {'product_id': 1000 + number % 8000, 'quantity': 1}
            self.assertEqual(shop.ask('POST', '/orders', token_of(70), {'lines': [line]}).status,
                             201)

        def gets(path, token):
            return lambda number: self.assertEqual(
                shop.ask('GET', path, token(number)).status, 200)
        opened = warmed.warm(shop, [comes_and_goes, places, *(gets(path, lambda _: token_of(70))
                                    for path in ('/products?category=1', '/products/1', '/orders',
                                                 '/orders/70')),
                                    gets('/me', lambda number: cold_token_of(1000 + number))])
        token, _ = self.login(71)
        begun = shop.data.log_size()
        line = {'lines': [{'product_id': 5, 'quantity': 1}]}
        password = {'email': 'customer71@shop.test', 'password': 'password-1'}
        calls = ((3, 0, 'GET', '/me', token), (4, 1, 'GET', '/products?category=1', token),
                 (5, 1, 'GET', '/products/1', token), (6, 2, 'POST', '/orders', token, line),
                 (7, 1, 'GET', '/orders', token), (8, 1, 'GET', '/orders/71', token),
                 (2, 1, 'POST', '/logout', token), (1, 2, 'POST', '/login', None, password),
                 ('3, not in memcached', 1, 'GET', '/me', cold_token_of(71)))
        print('\n  round trips to PostgreSQL:')
        with shop.relay.holding(0.4):
            for call, most, *request in calls:
                with self.subTest(call=call):
                    with shop.relay.counting() as trips:
                        answer = shop.ask(*request)
                    self.assertLess(answer.status, 300)
                    print('    call %s: %d' % (call, trips.most()))
                    self.assertLessEqual(trips.most(), most, shop.relay.unseen)
        warmed.tell_strangers(shop.data.log_from(begun), opened)

    @staticmethod
    @contextlib.contextmanager
    def asking_many(customers, method, path, body=lambda customer: b''):
        """The connections of clients that all ask at once, their answers not read."""
        lines = [socket.create_connection(('127.0.0.1', shop.port), 5) for _ in customers]
        try:
            for line, customer in zip(lines, customers):
                sent = body(customer)
                line.sendall(b'%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\n'
                             b'Authorization: Bearer %s\r\n'
                             b'Content-Type: application/json\r\nContent-Length: %d\r\n\r\n%s'
                             % (method, path, token_of(customer).encode(), len(sent), sent))
            yield lines
        finally:
            for line in lines:
                line.close()

    def leave(self, after, customer, method, path, body=b''):
        """Asks, and goes that many seconds later, whether there is an answer or not."""
        with self.asking_many([customer], method, path, lambda _: body):
            time.sleep(after)

    def test_a_burst_finds_its_tokens_in_memcached(self):
        """More requests at once than a small pool has connections."""
        if (its := place.of()) and its.is_trial:
            self.skipTest('QEMU takes one new connection after the other, and lets the rest wait '
                          'for a second')
        customers = range(1000, 1250)
        for customer in customers:
            shop.memcached(b'set %s 0 300 %d\r\n%s\r\n' % self.cached_as(customer))
        for many in (50, 100, 150, 200, 250, 250):  # the relay is slow to open connections
            begun = shop.data.log_size()
            with (shop.cache_relay.holding(0.2),
                  self.asking_many(customers[:many], b'GET', b'/me') as lines):
                answers = [line.recv(4096) for line in lines]
            for customer, answer in zip(customers, answers):
                self.assertTrue(answer.startswith(b'HTTP/1.1 200 '), answer)
                self.assertIn(b'{"id":%d,' % customer, answer)
        asked = [sql for *_, sql in asking.statements(shop.data.log_from(begun))]
        self.assertEqual(asked, [])

    @staticmethod
    def cached_as(customer):
        value = '%d\n%d\ncustomer%d@shop.test\nCustomer' % (
            customer, time.time() + 3600, customer)
        return key_of(token_of(customer)), len(value), value.encode()

    def test_password_hashes_hold_up_no_other_call(self):
        def password(customer):
            return written({'email': 'customer%d@shop.test' % customer, 'password': 'wrong'})
        with contextlib.closing(http.client.HTTPConnection(
                '127.0.0.1', shop.port, timeout=asking.SECONDS)) as other:

            def ask():
                other.request('GET', '/nothing')
                with other.getresponse() as answer:
                    self.assertEqual((answer.status, answer.read()[:1]), (404, b'{'))
            # Its connection is there before the others come. Those to a server on Windows are taken
            # by a thread of ours (beside.py), one after the other: on a busy computer one behind
            # 100 others was taken after up to half a second, and then answered within 15 ms.
            ask()

            def one_round():
                """Whether the other calls went on beside the hashes."""
                others, hashes, begun = 0, 90, time.monotonic()
                with self.asking_many(range(100), b'POST', b'/login', password) as lines:
                    while len(select.select(lines, [], [], 0)[0]) < hashes:
                        ask()
                        others += 1
                    # A hash computes for about 20 ms, and a call that waits for one takes longer.
                    # On a busy computer every call can; but then there are no more calls than
                    # hashes that ended.
                    took = 1000 * (time.monotonic() - begun) / max(others, 1)
                    print('%.1f ms for each of %d other calls' % (took, others), end=' ... ')
                    for line in lines:
                        line.settimeout(asking.SECONDS)
                        self.assertTrue(line.recv(4096).startswith(b'HTTP/1.1 401 '))
                return took < 15 or others > 2 * hashes
            # A server that lets calls wait for hashes does it in each round. Other programs did it
            # in one: every call took 106 ms and every hash seven times as long as it computes.
            self.assertTrue(any(one_round() for _ in range(ROUNDS)),
                            'in %d rounds the other calls waited for hashes' % ROUNDS)

    @staticmethod
    def left_and_sold(product):
        (row,) = shop.rows('select stock, (select sum(quantity) from order_lines where'
                           ' product_id = %d) as sold from products where id = %d'
                           % (product, product))
        return row['stock'] + (row['sold'] or 0)

    @staticmethod
    def connections(state='%'):
        (row,) = shop.rows("select count(*) as n from pg_stat_activity where usename = 'shop'"
                           " and state like '%s'" % state)
        return row['n']

    def test_orders_whose_clients_go_open_no_more_connections(self):
        order, before = b'{"lines":[{"product_id":402,"quantity":1}]}', self.left_and_sold(402)
        with shop.data.session() as other:
            other.stdin.write('begin; select id from products where id = 402 for update;\n')
            other.stdin.flush()
            self.assertEqual(other.stdout.readline(), '402\n')
            for n in range(100):
                self.leave(0.01, 700 + n, b'POST', b'/orders', order)
            self.assertGreater(self.connections('active'), 0)
            self.assertLessEqual(self.connections(), 20)
        self.until(10, lambda: not self.connections('active')
                   and not self.connections('idle in transaction%'))
        self.assertEqual(shop.ask('POST', '/orders', token_of(700), order).status, 201)
        self.assertEqual(self.left_and_sold(402), before)

    def test_an_order_that_fails_at_its_end_changes_nothing(self):
        order, before = {'lines': [{'product_id': 403, 'quantity': 1}]}, self.left_and_sold(403)
        shop.data.sql('create function refuse() returns trigger language plpgsql as'
                      " $$ begin raise exception 'refused'; end $$")
        for fails, kind, at in (
                ('take', '', 'before update on products'),  # no commit is on its way behind it
                ('place', '', 'after insert on order_lines'),
                ('commit', 'constraint',
                 'after insert on order_lines deferrable initially deferred')):
            with self.subTest(fails=fails):
                shop.data.sql('create %s trigger refuses %s for each row execute function refuse()'
                              % (kind, at))
                for _ in range(8):
                    self.refused(503, 'busy', 'POST', '/orders', token_of(90), order)
                shop.data.sql('drop trigger refuses on ' + at.split(' on ')[1].split()[0])
                (row,) = shop.rows('select stock from products where id = 403')
                self.assertEqual(row['stock'], 1000000000)
                self.assertEqual(self.connections('idle in transaction%'), 0)
        for _ in range(8):
            self.assertEqual(shop.ask('POST', '/orders', token_of(90), order).status, 201)
        self.assertEqual(self.left_and_sold(403), before)

    def test_a_client_that_goes_leaves_nothing_behind(self):
        """No transaction that holds its locks, and no answer that the next request reads."""
        order, before = b'{"lines":[{"product_id":401,"quantity":1}]}', self.left_and_sold(401)
        for relay in (shop.relay, shop.cache_relay):
            with relay.holding(0.05), concurrent.futures.ThreadPoolExecutor(8) as pool:
                gone = [pool.submit(self.leave, 0.02 * (customer % 8), customer, *request)
                        for customer in range(500, 564)
                        for request in ((b'POST', b'/orders', order), (b'GET', b'/me'))]
            for one in gone:
                one.result()
        for customer in range(600, 640):
            answer = shop.ask('GET', '/me', token_of(customer))
            self.assertEqual((answer.status, answer.json()['id']), (200, customer))
        self.assertEqual(shop.ask('POST', '/orders', token_of(600), order).status, 201)
        self.until(5, lambda: not self.connections('idle in transaction%'))
        self.assertEqual(self.left_and_sold(401), before)

    def test_a_client_that_goes_while_it_writes_holds_up_nobody(self):
        """Its statement goes on, and nobody else's waits behind it on the same connection."""
        gone, order = range(900, 903), {'lines': [{'product_id': 5, 'quantity': 1}]}

        def password(customer):
            return written({'email': 'customer%d@shop.test' % customer,
                            'password': 'password-%d' % (customer % 10)})
        customers = ', '.join(map(str, gone))
        # With the rows whose lock holds each up: a new session asks for its customer's.
        calls = [('customers where id in (%s)' % customers, b'POST', b'/login', password),
                 ('sessions where customer_id in (%s)' % customers, b'POST', b'/logout')]
        if shop.ask('GET', '/updates?queries=1').status == 200:  # a call of the other part
            calls.append(('world', b'GET', b'/updates?queries=1'))
        for rows, *call in calls:
            with self.subTest(call=call[1]), shop.data.session() as other:
                other.stdin.write('begin; select count(*) > 0 from (select from %s for update) l;\n'
                                  % rows)
                other.stdin.flush()
                self.assertEqual(other.stdout.readline(), 't\n')
                with self.asking_many(gone, *call):
                    self.until(10, lambda: self.connections('active') == len(gone))
                for _ in range(10):  # one after the other: a pool may lend what came back last
                    self.assertEqual(shop.ask('POST', '/orders', token_of(910), order).status, 201)
                self.assertLessEqual(self.connections(), 20)
            self.until(5, lambda: not self.connections('active'))
        # And they are signed out: the contract's call 2 deletes the row, and then the key.
        for customer in gone:
            self.until(5, lambda customer=customer: shop.ask(
                'GET', '/me', token_of(customer)).status == 401)

    def test_no_more_connections_than_it_was_told(self):
        with concurrent.futures.ThreadPoolExecutor(40) as pool:
            answers = list(pool.map(lambda n: shop.ask('GET', '/products?category=1',
                                                       token_of(100 + n)).status, range(400)))
        self.assertEqual(set(answers), {200})
        self.assertLessEqual(self.connections(), 20)


class Ports(Case):
    """What each of them speaks, beside what the calls over it show."""

    def has(self, what):
        if what in without:
            self.skipTest('a server without ' + what)

    def hello(self, *protocols, most=ssl.TLSVersion.TLSv1_3):
        """A connection on which the client speaks these, and trusts this server alone."""
        ways = ssl.create_default_context(cafile=shop.certificate)
        ways.maximum_version = most
        ways.set_alpn_protocols(protocols)
        plain = socket.create_connection(('127.0.0.1', shop.safe_port), asking.SECONDS)
        try:
            return ways.wrap_socket(plain, server_hostname='127.0.0.1')
        except OSError:
            plain.close()
            raise

    def test_tls_speaks_what_the_client_asks_for(self):
        cases = [('http/1.1', 'http/1.1'), ('h2', 'h2'), ('h2', 'http/1.1', 'h2')]
        if 'h2' in without:  # a client that would like it best gets what there is
            cases = [('http/1.1', 'http/1.1'), ('h2', 'http/1.1', 'http/1.1')]
        for *asked, spoken in cases:
            with self.subTest(asked=asked), self.hello(*asked) as line:
                self.assertEqual(line.version(), 'TLSv1.3')
                self.assertEqual(line.selected_alpn_protocol(), spoken)

    def test_as_many_connections_wait_as_the_contract_says(self):
        if shop.on_windows:  # which has room for 200 when it is asked as others are
            for port in shop.ports():
                self.assertEqual(shop.server.waiting(port), 1000)
            return
        with open('/proc/sys/net/core/somaxconn', encoding='ascii') as f:
            most = min(4096, int(f.read()))
        for port in shop.ports():
            said = subprocess.run(['ss', '-Hltn', 'sport = :%d' % port], capture_output=True,
                                  text=True, check=True)
            if not said.stdout:  # it answered, so it is a machine of its own that listens
                self.skipTest('no program of this computer listens at port %d' % port)
            self.assertEqual(int(said.stdout.split()[2]), most)

    def test_http2_takes_the_contracts_number_of_requests_at_once(self):
        """Without TLS, from a client that begins with HTTP/2's own words, and so gets HTTP/2."""
        self.has('h2c')
        with socket.create_connection(('127.0.0.1', shop.clear_port), asking.SECONDS) as line:
            line.sendall(b'PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n' + bytes([0, 0, 0, 4, 0, 0, 0, 0, 0]))
            with line.makefile('rb') as reply:
                head = reply.read(9)  # RFC 9113 4.1: the first frame is SETTINGS
                self.assertEqual(head[3], 4)
                settings = reply.read(int.from_bytes(head[:3], 'big'))
        said = dict(struct.iter_unpack('>HI', settings))
        self.assertEqual(said.get(3), 100)  # SETTINGS_MAX_CONCURRENT_STREAMS

    def test_no_older_tls(self):
        with self.assertRaises(ssl.SSLError):
            self.hello('http/1.1', most=ssl.TLSVersion.TLSv1_2).close()


class TechEmpower(techempower.Calls, Case):
    pass


class TechEmpowerOnce(techempower.Once, Case):
    pass


class TechEmpowerAway(techempower.Away, Case):
    pass


class Afterwards(Case):
    """After every other case, over each version: a run in which this fails does not count."""

    def test_no_thread_leaves_the_processors_of_the_server(self):
        # A server of TechEmpower's tests alone has no /me.
        asked = ('/db',) if shop.lacks_rows else ('/me', token_of(1))
        self.assertEqual(shop.ask('GET', *asked).status, 200)
        if shop.on_windows:
            self.assertEqual(shop.server.strays(), 0)
        else:
            self.assertEqual(processors.strays(shop.server.pid, os.sched_getaffinity(0)), [])

    def test_nothing_was_written_into_the_home_of_its_user(self):
        if shop.on_windows:
            self.skipTest('Windows gives a program no home of its own by a variable')
        self.assertEqual(os.listdir(shop.home), [])


class Neighbors(Case):
    """Last, by name and by main()'s order: they stop the two databases."""

    def test_1_without_memcached_all_goes_on(self):
        token = token_of(80)
        self.assertEqual(shop.ask('GET', '/me', token).status, 200)
        shop.data.stop_memcached()
        self.assertEqual(shop.ask('GET', '/me', token).status, 200)
        fresh, _ = self.login(80)
        for n in range(20):
            self.assertEqual(shop.ask('GET', '/products/%d' % (n + 1), fresh).status, 200)
        self.expect(shop.ask('POST', '/logout', fresh), 204)
        self.refused(401, 'not_signed_in', 'GET', '/me', fresh)
        shop.data.start_memcached()
        self.until(60, self.uses_memcached)

    def uses_memcached(self):
        """A server may have a client for each processor, and which of them is asked is the
        network's choice: 32 calls in a row leave out none of four."""
        cold = cold_token_of(82)
        for _ in range(32):
            shop.memcached(b'delete %s\r\n' % key_of(cold))
            self.assertEqual(shop.ask('GET', '/me', cold).status, 200)
            if shop.cached(cold) is None:
                return False
        return True

    def test_1_a_memcached_that_hangs_is_waited_for_a_second(self):
        """For each command: a look-up that misses sends two. Eight at once, since a client can
        see the same hang in several ways. Before each call memcached is in use again."""
        def tell(sig):
            shop.data.send_signal('memcached', sig)

        def ask(call, customer):
            if call == '/login':
                return shop.ask('POST', call, body={
                    'email': 'customer%d@shop.test' % customer,
                    'password': 'password-%d' % (customer % 10)}).status
            return shop.ask('GET' if call == '/me' else 'POST', call, token_of(customer)).status
        customers = range(830, 838)

        def warm():
            """Memcached answers for all of them, eight at once."""
            begun = shop.data.log_size()
            list(pool.map(lambda customer: ask('/me', customer), customers))
            return not list(asking.statements(shop.data.log_from(begun)))

        @contextlib.contextmanager
        def deletes_held():
            """The rows of the eight are locked. So a logout has found its token, and waits in the
            middle: what is measured behind it is memcached alone."""
            with shop.data.session() as other:
                other.stdin.write(
                    'begin; select count(*) from (select from sessions where token_hash in (%s)'
                    ' for update) l;\n' % ', '.join("'%s'" % bytea(token_of(customer))
                                                    for customer in customers))
                other.stdin.flush()
                self.assertEqual(other.stdout.readline(), '8\n')
                yield

        def deletes_wait():
            """All eight, or as many as the server has connections for: the others wait for one."""
            counts = []
            for _ in range(2):
                (row,) = shop.rows("select count(*) from pg_stat_activity where usename = 'shop'"
                                   " and wait_event_type = 'Lock'")
                counts.append(row['count'])
                time.sleep(0.2)
            return 0 < counts[0] == counts[1]
        for call, commands, wanted in (('/me', 2, 200), ('/login', 1, 200), ('/logout', 1, 204)):
            with concurrent.futures.ThreadPoolExecutor(8) as pool, self.subTest(call=call):
                try:
                    if call == '/logout':
                        self.until(30, warm)
                        with deletes_held():
                            asked = [pool.submit(ask, call, customer) for customer in customers]
                            self.until(10, deletes_wait)
                            tell(signal.SIGSTOP)
                            start = time.monotonic()
                    else:
                        tell(signal.SIGSTOP)
                        start = time.monotonic()
                        asked = [pool.submit(ask, call, customer) for customer in customers]
                    answers = [one.result() for one in asked]
                    took = time.monotonic() - start
                finally:
                    tell(signal.SIGCONT)
                self.assertEqual(answers, [wanted] * 8)
                self.assertLess(took, commands + 1.5)
            # A second without an answer is what a full server sees too: a client that then calls
            # memcached dead for a while has PostgreSQL do its work.
            self.until(5, self.uses_memcached)

    def test_2_without_postgresql_the_server_is_busy_and_comes_back(self):
        token = token_of(81)
        self.assertEqual(shop.ask('GET', '/me', token).status, 200)
        shop.data.stop_postgres(signal.SIGINT)
        self.assertEqual(shop.ask('GET', '/me', token).status, 200)
        line = {'lines': [{'product_id': 5, 'quantity': 1}]}
        for request in (('GET', '/products/1'), ('GET', '/products?category=1'), ('GET', '/orders'),
                        ('GET', '/orders/1'), ('POST', '/orders', token, line)):
            self.refused(503, 'busy', *request[:2], token, *request[3:])
        self.refused(503, 'busy', 'GET', '/me', cold_token_of(81))
        self.refused(503, 'busy', 'POST', '/login',
                     body={'email': 'customer81@shop.test', 'password': 'password-1'})
        shop.data.start_postgres()
        self.until(30, lambda: shop.ask('GET', '/products/1', token).status == 200)

    def test_3_it_ends_when_told(self):
        shop.server.send_signal(signal.SIGTERM)
        shop.server.wait(30)


class OfTokio(Case):
    """What the contract does not ask, and the server on Tokio does. vtr's and ASP.NET Core's let
    all 100 sign out (2026-12-30)."""

    def test_clients_who_go_before_their_turn_to_write_wait_no_longer(self):
        """Else those who are still there would come after them."""
        gone = range(1300, 1400)
        rows = 'from sessions where token_hash in (%s)' % ', '.join(
            "'%s'" % bytea(token_of(customer)) for customer in gone)
        with shop.data.session() as other:
            other.stdin.write('begin; select count(*) from (select %s for update) l;\n' % rows)
            other.stdin.flush()
            self.assertEqual(other.stdout.readline(), '100\n')
            with Database.asking_many(gone, b'POST', b'/logout'):
                time.sleep(1)
            time.sleep(0.5)
            begun = Database.connections('active')
            self.assertTrue(0 < begun <= 20, begun)  # else none had to wait for its turn
        self.until(20, lambda: not Database.connections('active'))
        time.sleep(0.5)
        (left,) = shop.rows('select count(*) as n ' + rows)
        self.assertEqual(100 - left['n'], begun)


PARTS = ('shop', 'techempower')


def passes(way, command, parts, only, output):
    """Whether all cases over it do, and how many were skipped. `output` gets the logs of a run
    that does not come to that."""
    global shop
    once = way == 'http1'
    kinds = []
    if 'shop' in parts:
        kinds += [Accounts, Cache, Products, Orders] + [Database, Ports] * once
        if '/tokio/' in command[0]:  # where servers/build.py puts it
            kinds += [OfTokio] * once
    if 'techempower' in parts:
        kinds += [TechEmpower] + [TechEmpowerOnce] * once
    kinds += [Afterwards]
    # These stop the databases, and at the end the server.
    if 'techempower' in parts:
        kinds += [TechEmpowerAway] * once
    if 'shop' in parts:
        kinds += [Neighbors] * once
    cases = unittest.TestSuite(
        case for kind in kinds for case in unittest.defaultTestLoader.loadTestsFromTestCase(kind)
        if only in case.id())
    if not cases.countTestCases():
        raise database.Missing('no case over %s has "%s" in its name' % (way, only))
    # The shop's orders have to be on the disk, so its part keeps PostgreSQL's own settings.
    shop = Shop(command, way, None if 'shop' in parts else database.TECHEMPOWER)
    shop.lacks_rows = 'techempower' in parts
    try:
        shop.start()
        ran = unittest.TextTestRunner(stream=sys.stdout, verbosity=2).run(cases)
        return ran.wasSuccessful(), len(ran.skipped)
    except BaseException:
        output.take(os.path.join(shop.data.sockets, 'server.log'), *shop.data.logs())
        raise
    finally:
        shop.stop()


def main():
    global without
    ways, parts, only, command = None, PARTS, '', sys.argv[1:]
    unknown, machine = False, None
    while len(command) > 1 and command[0] in ('--over', '--part', '--only', '--without',
                                              '--databases', '--built-elsewhere'):
        if command[0] == '--built-elsewhere':
            unknown, command = True, command[1:]
            continue
        if command[0] == '--over':
            ways = command[1].split(',')
        elif command[0] == '--part':
            parts = [command[1]]
        elif command[0] == '--without':
            without = command[1].split(',')
        elif command[0] == '--databases':
            machine = command[1]
        else:
            only = command[1]
        command = command[2:]
    ways = ways or [way for way in asking.WAYS if way not in without]
    if (not command or command[0].startswith('-') or not set(ways) <= set(asking.WAYS)
            or set(ways) & set(without) or not set(parts) <= set(PARTS)
            or not set(without) <= {'h2c', 'h2', 'h3', '/cached-queries', '/fortunes'}):
        print(__doc__.strip(), file=sys.stderr)
        return 2
    ours = built.in_tree(command[0])
    why = built.not_built(ours) if ours else not unknown and built.why_not(command[0])
    if why and not unknown:
        print('conformance:', why, file=sys.stderr)
        return 1
    techempower.Asking.without = without
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))
    with kept_output.Output(database.folder()) as output:
        status = run(ways, command, parts, only, output, machine)
    if why and status != 1:  # else the last line is the reason, which suite.py shows
        print('This says nothing of the sources:', why)
    return status


def run(ways, command, parts, only, output, machine):
    """The exit status."""
    passed = 'passed' if not without else 'passed WITHOUT ' + ', '.join(without)
    results = {}
    try:
        place.take(machine, command[0].endswith('.exe'))
        for way in ways:
            if not asking.can(way):
                results[way] = 'not run: no curl that speaks ' + asking.WAYS[way][3]
                continue
            print('== over', way, flush=True)
            with (on_windows.ports() if command[0].endswith('.exe')
                  else contextlib.nullcontext()):
                does, skipped = passes(way, command, parts, only, output)
            results[way] = passed + ', but for %d skipped' % skipped * bool(skipped)
            if not does:
                results[way] = 'FAILED'
    except database.Missing as why:
        output.tell()
        print('conformance:', why, file=sys.stderr)
        return 1
    output.has_verdict()
    print('\n'.join('%-5s %s' % one for one in results.items()))
    if 'FAILED' in results.values():
        return 1
    return 0 if set(results.values()) == {'passed'} else 3


if __name__ == '__main__':
    sys.exit(main())
