#!/usr/bin/env python3
"""The routes on hello-web's page are the table that the compiler made of them: routes_test.py
PROGRAM, which is routes_table.cpp. Mutations: mutations.json."""
import re
import subprocess
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import routes  # noqa: E402  (its directory is known only now)
import tree  # noqa: E402

LINES = []


def of_the_page(picture):
    """The rows of the PICTURE as routes_table.cpp prints the compiler's table."""
    out = []
    for group in re.findall(r'<tbody>(.*?)</tbody>', picture, re.S):
        length, = re.findall(r'<th [^>]*>(\w+)</th>', group)
        for row, cells in re.findall(r'<tr (data-[^>]*)>(.*?)</tr>', group, re.S):
            data = dict(re.findall(r'data-(\w+)="([^"]*)"', row))
            text = data.get('path') or '%(before)s{%(kind)s}%(after)s' % data
            for method in re.findall(r'<span>(?:<i>)?(\w+)', cells):
                out.append('|'.join([length, data.get('places', ''), text, method]))
    return out


class Routes(unittest.TestCase):
    def setUp(self):
        self.page = routes.values(tree.read('examples/hello-web/hello.cpp'))

    def test_the_picture_is_the_compilers_table(self):
        self.assertEqual(sorted(of_the_page(self.page['lengths'])), sorted(LINES))
        self.assertEqual(len(LINES), int(self.page['route_count']))

    def test_the_marked_characters_are_those_looked_at(self):
        rows = re.findall(r'data-places="([^"]*)".*?<code>(.*?)</code>', self.page['lengths'])
        self.assertTrue(rows)
        for places, code in rows:
            marked, at = [], 0
            for piece in re.findall(r'<i>.</i>|.', code):
                marked += [str(at)] if piece.startswith('<i>') else []
                at += 1
            self.assertEqual(' '.join(sorted(marked, key=int)),
                             ' '.join(sorted(places.split(), key=int)), code)

    def test_the_method_or_the_type_is_marked_where_it_tells_two_routes_apart(self):
        picture = self.page['lengths'].replace('<wbr>', '')
        marked = {path: re.findall(r'<i>([^<]*)</i>', ''.join(re.findall('<span>.*?</span>', row)))
                  for path, row in re.findall(r'data-path="([^"]*)"(.*?)</tr>', picture, re.S)}
        self.assertEqual({path: words for path, words in marked.items() if words}, {
            '/': ['text/plain', 'text/html'], '/items': ['GET', 'POST'],
            '/ntp': ['text/plain', 'application/json']})
        several = {}
        for line in LINES:
            several.setdefault(line.split('|')[2], []).append(line)
        self.assertEqual({path: len(words) for path, words in marked.items() if words},
                         {path: len(each) for path, each in several.items() if len(each) > 1})

    def test_a_long_name_breaks_after_a_sign_and_not_inside_of_a_word(self):
        self.assertEqual(tree.code('web::a_b(c, "text/x")<'),
                         'web::<wbr>a_<wbr>b(<wbr>c, "text/<wbr>x")&lt;')
        self.assertEqual(tree.code('/items'), '/items')
        self.assertIn('web::<wbr>time_<wbr>status_<wbr>page', self.page['lengths'])

    def test_the_example_looks_where_the_compiler_does(self):
        places, = {line.split('|')[1] for line in LINES
                   if line.split('|')[2] == self.page['example']}
        looked = re.findall(r'character (\d+) is <b>(.)</b>', self.page['steps'])
        self.assertEqual(looked, [(str(int(at) + 1), self.page['example'][int(at)])
                                  for at in places.split()])


if __name__ == '__main__':
    LINES += subprocess.run([sys.argv.pop(1)], check=True, capture_output=True,
                            text=True).stdout.splitlines()
    unittest.main()
