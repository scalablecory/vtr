#!/usr/bin/env python3
"""Tests of lists.py: the lists from this tree, so they fail when a guide's index or a board's
page changed its shape, and the refusals on texts of their own. A new guide or board passes.
Mutations: mutations.json."""
import re
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import lists  # noqa: E402
import tree  # noqa: E402

INDEX = '''# Guides

### core

- [arena](core/arena/USAGE.md): take many, give back at once. **shippable**
- [log](core/log/USAGE.md): say `what` happens. **informed demo**

### hal

- [uefi](../hal/uefi/USAGE.md): before <the> system. **informed demo**

<!-- end generated -->
'''
GUIDE = '''# arena

## A first program

Reads a [list](x.md) of names,
in **one** go:

More words.

<!-- example: examples/first.cpp -->
```cpp
int main() { return 1 < 2 && 3; }
```

## Next

```cpp
int other();
```
'''
SUPPORT = '''# Boards

| Board | tested | emulated | modeled | host-tested | unfinished | unstarted | not needed |
|---|---|---|---|---|---|---|---|
| [One (x)](one.md) | 1 | 0 | 1 | 0 | 0 | 0 | 1 |
| [Two](two.md) | 0 | 0 | 0 | 0 | 0 | 1 | 0 |

- **tested**: a run passed. More.
- **emulated**: in an
  emulator. More.
- **modeled**: a model.
- **host-tested**: elsewhere.
- **unfinished**: no test.
- **unstarted**: no code.
- **not needed**: a reason.

End.
'''
ONE = '''<!-- generated -->

# One: support

**Hardware: 1 tested.**
No run is missing.

A small [board](x.md) & more.

See [its README](x.md).

## Hardware

| Function | Level | Component | Evidence | Left to do |
|---|---|---|---|---|
| Clock | **modeled** | - | - | - |
| Start | **tested at dd95dec6d, changed since** | `a` | - | - |
| RTC | **not needed** | - | none | - |

## Libraries

| Library | Level |
|---|---|
| Other | **tested** | - |
'''
TWO = ONE.replace('| Clock | **modeled**', '| Clock | **unstarted**').replace(
    '| Start | **tested at dd95dec6d, changed since** | `a` | - | - |\n', '')


def reader(**changed):
    """A tree of the texts above, with some of them CHANGED."""
    texts = {'index': INDEX, 'guide': GUIDE, 'support': SUPPORT, 'one': ONE, 'two': TWO} | changed
    files = {'libraries/USAGE.md': 'index', 'libraries/core/arena/USAGE.md': 'guide',
             'libraries/core/log/USAGE.md': 'guide', 'hal/uefi/USAGE.md': 'guide',
             'platforms/support/README.md': 'support', 'platforms/support/one.md': 'one',
             'platforms/support/two.md': 'two'}
    return lambda path: texts[files[path]]


class FromTheTree(unittest.TestCase):
    def test_each_guide_is_there_once_with_its_link(self):
        page = lists.libraries()
        guides = re.findall(r'^- \[.+?\]\((.+?)\)', tree.read('libraries/USAGE.md'), re.M)
        self.assertGreater(len(guides), 100)
        self.assertEqual(int(page['count']), len(guides))
        links = re.findall(r'/blob/main/(\S+?/USAGE\.md)"', page['libraries'])
        self.assertEqual(len(set(links)), len(guides))
        for path in links:
            self.assertTrue((tree.ROOT / path).is_file(), path)
        # Most have a program, or the heading that is looked for has another name now.
        self.assertGreater(page['libraries'].count('<pre>'), len(guides) // 2)

    def test_each_board_is_there_with_its_functions(self):
        page = lists.boards()
        pages = list((tree.ROOT / 'platforms/support').glob('*.json'))
        boards = [path for path in pages if (path.with_suffix('.md')).is_file()]
        self.assertEqual(int(page['count']), len(boards))
        self.assertEqual(page['boards'].count('class="board"'), len(boards))
        self.assertGreater(page['boards'].count('<li>'), 100)

    def test_no_markdown_is_left(self):
        for text in (lists.libraries()['libraries'], lists.boards()['boards']):
            words = re.sub(r'<pre>.*?</pre>', '', text, flags=re.S)
            self.assertNotRegex(words, r'\]\(|\*\*|`')


class Libraries(unittest.TestCase):
    def test_the_words_of_the_page(self):
        page = lists.libraries(reader())
        self.assertEqual((page['count'], page['polished']), ('3', '1'))
        self.assertEqual(page['areas'], '<a href="#core">core</a> <a href="#hal">hal</a>')
        self.assertIn('<b>arena</b> <span>take many, give back at once.</span> '
                      '<i class="ready">polished</i>', page['libraries'])
        self.assertIn('<span>say <code>what</code> happens.</span> <i>rough edges</i>',
                      page['libraries'])
        self.assertIn('before &lt;the&gt; system.', page['libraries'])
        self.assertIn('/blob/main/hal/uefi/USAGE.md">The guide of uefi</a>', page['libraries'])
        # The sentence of an area is below its own heading, and "?." of the index is a "?".
        self.assertRegex(page['libraries'], r'<h2>hal</h2>\n<p>.*boards\.html.*</p>\n<details>')
        self.assertIn('<h2>core</h2>\n<details>', page['libraries'])
        asks = lists.library('phy', 'a', 'is the cable in?.', 'shippable', lambda path: GUIDE)
        self.assertIn('is the cable in?</span>', asks)

    def test_a_first_program_and_the_words_before_it(self):
        arena = lists.library('arena', 'a', '', 'shippable', lambda path: GUIDE)
        self.assertIn('<p>Reads a list of names, in <strong>one</strong> go:</p>\n<pre><code>'
                      'int main() { return 1 &lt; 2 &amp;&amp; 3; }</code></pre>', arena)
        self.assertNotIn('More words', arena)

    def test_a_guide_without_a_first_program_has_its_link(self):
        guide = GUIDE.replace('A first program', 'What you get')
        self.assertIsNone(lists.first_program(guide))
        out = lists.library('arena', 'a', '', 'shippable', lambda path: guide)
        self.assertNotIn('<pre>', out)
        self.assertRegex(out, r'<p>Its guide has no first program\. <a .*The guide of arena')
        # Only the part with that name is looked at.
        self.assertIsNone(lists.first_program(GUIDE.replace('```cpp\nint main', '```sh\nint main')))

    def test_an_index_of_another_shape(self):
        for index, why in ((INDEX.replace('**shippable**', 'shippable'), 'under core'),
                           (INDEX.replace('**shippable**', '**done**'), 'grade of arena.*done'),
                           ('# Guides\n', 'the areas'),
                           (INDEX.replace('- [uefi]', '[uefi]'), 'under hal')):
            with self.subTest(why), self.assertRaisesRegex(tree.Stale, why):
                lists.libraries(reader(index=index))


class Boards(unittest.TestCase):
    def test_the_words_of_the_page(self):
        page = lists.boards(reader())
        self.assertEqual((page['count'], page['hardware']),
                         ('2', 'Physical boards with recorded runs: One (x).'))
        self.assertIn('<b>One <i class="one">(x)</i></b>', page['boards'])
        self.assertIn('</span> 1 tested, 1 modeled; the code of 1 has changed since '
                      'the tested run</span>',
                      page['boards'])
        self.assertIn('</span> 1 unstarted</span>', page['boards'])
        self.assertIn('<p>A small board &amp; more.</p>', page['boards'])
        self.assertEqual(re.findall(r'<li><i class="dot (.*?)"></i>(.*?): <span>(.*?)</span>',
                                    page['boards']),
                         [('tested', 'Start', 'tested, but its code has changed since that run'),
                          ('modeled', 'Clock', 'modeled'), ('unstarted', 'Clock', 'unstarted')])
        self.assertEqual(re.findall(r'<i class="square (.*?)">', page['boards']),
                         ['tested', 'modeled', 'unstarted'])

    def test_the_levels_that_are_used_are_explained_by_a_sentence(self):
        levels = lists.boards(reader())['levels']
        self.assertEqual(re.findall(r'</i>(.*?)</dt><dd>(.*?)</dd>', levels),
                         [('tested', 'a run passed.'), ('modeled', 'a model.'),
                          ('unstarted', 'no code.')])

    def test_no_run_on_any_board(self):
        support = SUPPORT.replace('| 1 | 0 | 1 |', '| 0 | 1 | 1 |')
        page = lists.boards(reader(support=support, one=ONE.replace(
            'tested at dd95dec6d, changed since', 'emulated')))
        self.assertEqual(page['hardware'], 'vtr has not run on a physical board yet.')
        self.assertNotIn('changed', page['boards'])
        two = lists.boards(reader(support=SUPPORT.replace('| 0 | 0 | 0 | 0 | 0 | 1 |',
                                                          '| 1 | 0 | 1 | 0 | 0 | 0 |'), two=ONE))
        self.assertEqual(two['hardware'], 'Physical boards with recorded runs: One (x), Two.')

    def test_a_run_in_a_virtual_machine_is_none_on_a_physical_board(self):
        self.assertEqual(lists.where_it_ran(['A virtual machine (x86-64)']),
                         'vtr has not run on a physical board yet. '
                         'The A virtual machine (x86-64) has recorded runs.')
        self.assertEqual(lists.where_it_ran(['A virtual machine', 'Pi']),
                         'Physical boards with recorded runs: Pi. '
                         'The A virtual machine has recorded runs.')

    def test_a_page_that_says_other_than_the_table(self):
        for one in (ONE.replace('| Clock | **modeled**', '| Clock | **emulated**'),
                    ONE.replace('| RTC | **not needed**', '| RTC | **guessed**'),
                    ONE.replace('## Hardware', '## Functions')):
            with self.assertRaisesRegex(tree.Stale, 'one.md has other functions'):
                lists.boards(reader(one=one))

    def test_a_board_without_words_and_an_index_of_another_shape(self):
        with self.assertRaisesRegex(tree.Stale, r'what One \(x\) is'):
            lists.boards(reader(one=ONE.replace('A small [board](x.md) & more.\n\n', '')))
        for support in (SUPPORT.replace('- **modeled**', '- **model**'),
                        SUPPORT.replace('.md) |', '.html) |')):
            with self.assertRaisesRegex(tree.Stale, 'the table and the levels'):
                lists.boards(reader(support=support))


if __name__ == '__main__':
    unittest.main()
