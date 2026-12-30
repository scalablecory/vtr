"""The cases of conformance.py for the second part of the contract, techempower.md.

They are mixed into its Case, which brings `shop`, `until` and `refused`.
"""
import concurrent.futures
import contextlib
import email.utils
import html.parser
import http.client
import json
import os
import re
import signal
import socket
import time

import asking
import database
import warmed

LAST = 10000  # of the ids, and of the numbers


class Page(html.parser.HTMLParser):
    """The tags of a page in their order, and the text of each cell with its escapes undone."""

    def __init__(self, text):
        super().__init__()
        self.tags, self.cells, self.inside = [], [], False
        self.feed(text)
        self.close()

    def handle_decl(self, decl):
        self.tags.append('!' + decl.lower())

    def handle_starttag(self, tag, attrs):
        self.tags.append(tag)
        if tag in ('td', 'th', 'title'):
            self.cells.append('')
        self.inside = tag in ('td', 'th', 'title')

    def handle_endtag(self, tag):
        self.tags.append('/' + tag)
        self.inside = False

    def handle_data(self, data):
        if self.inside:
            self.cells[-1] += data
        else:
            self.tags.append(data)  # white space between two elements, which must not be


def kinds(sent):
    """The letters of PostgreSQL's messages: a letter, a length that counts itself, the rest. A
    search for one would find it in the numbers of another too."""
    letters, at = '', 0
    while at < len(sent):
        letters += chr(sent[at])
        at += 1 + int.from_bytes(sent[at + 1:at + 5], 'big')
    return letters


def answers_on(line, count):
    """So many answers of HTTP/1.1 on one connection: the status, the head and the body of each."""
    with line.makefile('rb') as reply:
        for _ in range(count):
            status = int(reply.readline().split()[1])
            head = http.client.parse_headers(reply)
            if head['Content-Length'] is not None:
                yield status, head, reply.read(int(head['Content-Length']))
                continue
            body = b''
            while size := int(reply.readline(), 16):
                body += reply.read(size)
                reply.readline()
            reply.readline()
            yield status, head, body


class Asking:
    without = ()  # calls that the server is said not to have (yet)

    def needs(self, path):
        if path.split('?')[0] in self.without:
            self.skipTest('without ' + path)

    def get(self, path, kind='application/json'):
        self.needs(path)
        answer = self.shop.ask('GET', path, head={'Accept-Encoding': 'gzip, br, zstd'})
        self.assertEqual(answer.status, 200, path)
        self.look_at(answer.head, kind)
        return answer.json() if kind == 'application/json' else answer.body.decode()

    def look_at(self, head, kind):
        self.assertIn(head['Content-Type'].lower().replace(' ', ''),
                      (kind, kind + ';charset=utf-8'))
        self.assertTrue(head['Server'])
        self.assertLess(abs(email.utils.parsedate_to_datetime(head['Date']).timestamp()
                            - time.time()), 5)
        self.assertIsNone(head['Content-Encoding'])
        if self.shop.way in ('http1', 'https'):
            self.assertTrue(head['Content-Length'] or head['Transfer-Encoding'])

    def table(self, name):
        return {row['id']: row['randomnumber'] for row in self.shop.rows('select * from ' + name)}

    def are_rows(self, answer, kept):
        for row in answer:
            self.assertEqual(list(row), ['id', 'randomNumber'])
            self.assertEqual(row['randomNumber'], kept[row['id']])


class Calls(Asking):
    """Over each version of HTTP."""

    def test_plaintext_and_json(self):
        self.assertEqual(self.get('/plaintext', 'text/plain'), 'Hello, World!')
        self.assertEqual(self.get('/json'), {'message': 'Hello, World!'})

    def test_db_answers_one_row_that_was_drawn(self):
        rows = [self.get('/db') for _ in range(12)]
        self.are_rows(rows, self.table('world'))
        self.assertGreater(len({row['id'] for row in rows}), 6)

    def test_rows_are_drawn_from_the_whole_table(self):
        for path, table in (('/queries?queries=500', 'world'),
                            ('/cached-queries?count=500', 'cachedworld')):
            if path.split('?')[0] in self.without:
                continue
            with self.subTest(path=path):
                rows = self.get(path)
                self.are_rows(rows, self.table(table))
                ids = {row['id'] for row in rows}
                self.assertGreater(len(ids), 450)  # of 500 about 488 differ
                self.assertLess(min(ids), 500)
                self.assertGreater(max(ids), LAST - 500)

    def test_what_is_no_number_counts_as_1_and_more_than_500_as_500(self):
        for path in ('/queries?queries=', '/cached-queries?count=', '/updates?queries='):
            if path.split('?')[0] in self.without:
                continue
            with self.subTest(path=path):
                for text, count in (('1', 1), ('2', 2), ('20', 20), ('500', 500), ('501', 500),
                                    ('99999999999', 500), ('9' * 30, 500), ('0', 1), ('-7', 1),
                                    ('', 1), ('x', 1), ('1.5', 1), ('-' + '9' * 30, 1)):
                    with self.subTest(text=text):
                        self.assertEqual(len(self.get(path + text)), count)
                self.assertEqual(len(self.get(path.split('?')[0])), 1)

    def test_updates_are_kept_and_answered(self):
        before = self.table('world')
        rows = self.get('/updates?queries=500')
        after = self.table('world')
        self.are_rows(rows, after)
        self.assertEqual(len({row['id'] for row in rows}), 500)
        numbers = [row['randomNumber'] for row in rows]
        self.assertTrue(all(1 <= number <= LAST for number in numbers))
        self.assertGreater(len(set(numbers)), 450)
        ids = {row['id'] for row in rows}
        self.assertEqual({n: before[n] for n in before if n not in ids},
                         {n: after[n] for n in after if n not in ids})
        self.assertGreater(sum(before[n] != after[n] for n in ids), 450)

    def test_no_row_of_world_is_kept_in_the_server(self):
        self.get('/queries?queries=500')
        self.shop.data.sql('update world set randomnumber = 20000 + id')
        rows = self.get('/queries?queries=500') + [self.get('/db')]
        self.assertEqual({row['randomNumber'] - row['id'] for row in rows}, {20000})

    def fortunes(self):
        """The page's rows, after a look at all that is around them."""
        text = self.get('/fortunes', 'text/html')
        page = Page(text)
        row = ['tr', 'td', '/td', 'td', '/td', '/tr']
        count = (len(page.cells) - 3) // 2
        self.assertEqual(page.tags, [
            '!doctype html', 'html', 'head', 'title', '/title', '/head', 'body', 'table', 'tr',
            'th', '/th', 'th', '/th', '/tr', *row * count, '/table', '/body', '/html'])
        self.assertEqual(page.cells[:3], ['Fortunes', 'id', 'message'])
        return text, [(int(n), words) for n, words in zip(page.cells[3::2], page.cells[4::2])]

    def test_fortunes_are_sorted_escaped_and_never_kept(self):
        self.needs('/fortunes')
        more = [(0, 'Additional fortune added at request time.')]
        for change in ('', "insert into fortune values (13, '<b class=\"x\">&amp; ''Zoë'' 漆</b>'),"
                           " (14, 'a'), (15, 'B')", 'delete from fortune where id > 12'):
            with self.subTest(change=change):
                if change:
                    self.shop.data.sql(change)
                kept = [(row['id'], row['message'])
                        for row in self.shop.rows('select * from fortune')]
                text, rows = self.fortunes()
                self.assertEqual(rows, sorted(kept + more, key=lambda row: row[1]))
                self.assertIn('フレームワークのベンチマーク', text)
                self.assertNotIn('<script', text)
        self.assertEqual(len(rows), 13)


class Once(Asking):
    """What does not depend on the version of HTTP, over HTTP/1.1."""

    def statements_of(self, work):
        """What PostgreSQL was sent meanwhile: how, and the name that the contract gives it."""
        with open(os.path.join(database.HERE, 'techempower.md'), encoding='utf-8') as f:
            block = re.findall(r'```sql\n(.*?)```', f.read(), re.S)[1]
        names = {' '.join(text.replace(';', ' ').split()): name for name, text in re.findall(
            r'^-- (\w+) .*\n((?:(?!--).*\n)+)', block, re.M)}
        self.assertEqual(len(names), 4)
        begun = self.shop.data.log_size()
        work()
        sent = [(how, sql) for _, how, sql in asking.statements(self.shop.data.log_from(begun))
                if 'pg_' not in sql]
        for how, sql in sent:
            self.assertIn(sql, names)
            self.assertRegex(how, r'execute (?!<unnamed>)')
        return [names[sql] for _, sql in sent]

    def test_postgresql_has_the_settings_of_these_tests(self):
        """Unless the shop's part runs too, whose orders have to be on the disk."""
        off = self.shop.data.more.get('synchronous_commit') == 'off'
        said = {row['name']: row['setting'] for row in self.shop.rows(
            "select name, setting from pg_settings where name in ('synchronous_commit',"
            " 'wal_level', 'max_connections', 'random_page_cost', 'listen_addresses')")}
        self.assertEqual(said.pop('listen_addresses'), self.shop.data.addresses())
        self.assertEqual(said, {
            'synchronous_commit': 'off', 'wal_level': 'minimal', 'max_connections': '2000',
            'random_page_cost': '2'} if off else {
            'synchronous_commit': 'on', 'wal_level': 'replica', 'max_connections': '110',
            'random_page_cost': '4'})

    def test_each_row_is_read_by_a_statement_of_its_own(self):
        for path, wanted in (('/db', ['world']), ('/queries?queries=7', ['world'] * 7),
                             ('/updates?queries=7', ['world'] * 7 + ['renew']),
                             ('/fortunes', ['fortunes']), ('/plaintext', []), ('/json', [])):
            if path in self.without:
                continue
            with self.subTest(path=path):
                self.assertEqual(self.statements_of(lambda: self.shop.ask('GET', path)), wanted)

    def test_each_statement_ends_by_itself(self):
        """By a Sync of its own, so that one that fails does not end the others."""
        for path, statements in (('/queries?queries=7', 7), ('/updates?queries=7', 8)):
            with self.subTest(path=path):
                self.get(path)  # the start of a connection has another form
                with self.shop.relay.noting() as noted:
                    self.get(path)
                sent = kinds(noted)
                self.assertEqual((sent.count('E'), sent.count('S')), (statements, statements))

    def test_cached_rows_are_read_once(self):
        def ask(times):
            with contextlib.closing(http.client.HTTPConnection(
                    '127.0.0.1', self.shop.port, timeout=asking.SECONDS)) as line:
                for _ in range(times):
                    line.request('GET', '/cached-queries?count=500')
                    with line.getresponse() as answer:
                        rows.extend(json.loads(answer.read()))
        self.needs('/cached-queries')
        rows = []
        read = self.statements_of(lambda: ask(300))
        self.assertEqual(set(read), {'cached'})
        # A request may draw a row twice before it has it: some 125 times until all are there.
        self.assertLess(len(read), LAST * 1.05)
        self.assertLess(len(self.statements_of(lambda: ask(20))), 10)
        self.are_rows(rows, self.table('cachedworld'))

    def test_no_call_waits_for_postgresql_more_often_than_it_has_to(self):
        calls = {'/db': 1, '/queries?queries=20': 1, '/queries?queries=500': 1, '/fortunes': 1,
                 '/updates?queries=20': 2, '/plaintext': 0, '/json': 0}
        calls = {path: most for path, most in calls.items()
                 if path.split('?')[0] not in self.without}
        opened, begun = self.warm(), self.shop.data.log_size()
        print('\n  round trips to PostgreSQL:')
        with self.shop.relay.holding(0.4):
            for path, most in calls.items():
                with self.subTest(path=path):
                    with self.shop.relay.counting() as trips:
                        self.assertEqual(self.shop.ask('GET', path).status, 200)
                    print('    %s: %d' % (path, trips.most()))
                    self.assertLessEqual(trips.most(), most, self.shop.relay.unseen)
        warmed.tell_strangers(self.shop.data.log_from(begun), opened)

    def warm(self):
        """The server's connections, each of which has the statements of its kind prepared. All the
        calls are made: a server can have connections that some of them never use."""
        return warmed.warm(self.shop, [
            lambda _, path=path: self.assertEqual(self.shop.ask('GET', path).status, 200)
            for path in ('/db', '/queries?queries=20', '/queries?queries=500', '/fortunes',
                         '/updates?queries=20') if path.split('?')[0] not in self.without])

    def test_four_that_ask_for_500_rows_at_once_each_wait_for_postgresql_once(self):
        """What one alone gets, a client among others gets too."""
        self.warm()
        with (concurrent.futures.ThreadPoolExecutor(4) as many, self.shop.relay.holding(0.4),
              self.shop.relay.counting(across=False) as trips):
            for answer in list(many.map(lambda _: self.shop.ask('GET', '/queries?queries=500'),
                                        range(4))):
                self.assertEqual(answer.status, 200)
        print('\n  round trips of four at once:', trips.most())
        self.assertEqual(trips.most(), 1, self.shop.relay.unseen)

    def test_pipelined_requests_are_answered_in_their_order(self):
        asked = ['/plaintext'] * 40 + ['/json', '/db', '/plaintext', '/queries?queries=3'] * 6
        with socket.create_connection(('127.0.0.1', self.shop.port), asking.SECONDS) as line:
            line.sendall(b''.join(b'GET %s HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n' % path.encode()
                                  for path in asked))
            answers = list(answers_on(line, len(asked)))
        for path, (status, head, body) in zip(asked, answers):
            self.assertEqual(status, 200)
            self.look_at(head, 'text/plain' if path == '/plaintext' else 'application/json')
            if path == '/plaintext':
                self.assertEqual(body, b'Hello, World!')
            elif path == '/json':
                self.assertEqual(body, b'{"message":"Hello, World!"}')
            elif path == '/db':
                self.assertEqual(list(json.loads(body)), ['id', 'randomNumber'])
            else:
                self.assertEqual(len(json.loads(body)), 3)

    def test_many_updates_at_once_all_end(self):
        def ask(_):
            answers = []
            with contextlib.closing(http.client.HTTPConnection(
                    '127.0.0.1', self.shop.port, timeout=asking.SECONDS)) as line:
                for _ in range(25):
                    line.request('GET', '/updates?queries=100')
                    with line.getresponse() as answer:
                        answers.append((answer.status, len(json.loads(answer.read()))))
            return answers
        with concurrent.futures.ThreadPoolExecutor(32) as pool:
            answers = [one for some in pool.map(ask, range(32)) for one in some]
        self.assertEqual(set(answers), {(200, 100)})


class Away(Asking):
    """While PostgreSQL is."""

    def test_without_postgresql_the_tests_that_need_it_are_busy(self):
        self.shop.data.stop_postgres(signal.SIGINT)
        try:
            for path in ('/db', '/queries?queries=20', '/updates?queries=20', '/fortunes'):
                if path in self.without:
                    continue
                self.refused(503, 'busy', 'GET', path)
            self.get('/plaintext', 'text/plain')
            self.get('/json')
        finally:
            self.shop.data.start_postgres()
        self.until(30, lambda: self.shop.ask('GET', '/updates?queries=20').status == 200)
