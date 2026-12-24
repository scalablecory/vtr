"""The numbers with a unit that a usage guide's text states and that nothing holds: neither
the expected output of one of its component's examples nor the component's README has them.
usage.py lists them for a reader to look through. Many are fair: an example's input, a
voltage from a data sheet. So this is no check, and a guide is not wrong because it is here."""
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import usage_guide  # noqa: E402

# How a unit is written: what it is compared as.
UNITS = {'°C': 'C', '%': '%', 'percent': '%', 'µs': 'us', 'μs': 'us', 'times': 'times'}
for _one, _words in (('ns', 'nanosecond'), ('us', 'microsecond'), ('ms', 'millisecond'),
                     ('s', 'second'), ('min', 'minute'), ('h', 'hour'), ('d', 'day'),
                     ('B', 'byte'), ('bit', 'bit'), ('samples', 'sample'),
                     ('frames', 'frame'), ('instructions', 'instruction'),
                     ('cycles', 'cycle')):
    UNITS.update({_one: _one, _words: _one, _words + 's': _one})
UNITS.update({u: u for u in ('kB', 'KB', 'KiB', 'MB', 'MiB', 'GB', 'GiB', 'Hz', 'kHz', 'MHz',
                             'GHz', 'dB', 'ppm', 'ppb', 'mA', 'mV', 'V', 'W', 'C')})
NUMBER = r'(?<![\w.,])(\d[\d,]*(?:\.\d+)?)'
WITH_UNIT = re.compile(NUMBER + r'(?:-| |\n {0,4})?(%s)(?!\w)' % '|'.join(
    re.escape(u) for u in sorted(UNITS, key=len, reverse=True)))
CODE_SPAN = re.compile(r'`[^`]*`')
AROUND = 30  # characters shown on each side


def with_units(text):
    """[(number, unit as compared, match)]"""
    return [(m.group(1).replace(',', ''), UNITS[m.group(2)], m)
            for m in WITH_UNIT.finditer(text)]


def blank(match):
    """As many spaces as the match has characters, its line ends kept."""
    return re.sub(r'[^\n]', ' ', match.group())


def loose(d, text):
    """[(line, the number with the words around it)] of the guide `text` of the component in
    directory d. Code is left out. An output's number counts without its unit too: that may
    stand in another column or line."""
    d = pathlib.Path(d)
    outputs = '\n'.join(f.read_text(encoding='utf-8') for f in sorted(
        (d / 'examples').rglob('*' + usage_guide.OUTPUT_SUFFIX)))
    readme = d / 'README.md'
    readme = readme.read_text(encoding='utf-8') if readme.is_file() else ''
    held = {(n, u) for n, u, _ in with_units(readme)}
    printed = {n.replace(',', '') for n in re.findall(NUMBER, outputs)}
    said = CODE_SPAN.sub(blank, usage_guide.prose(text))
    return [(said.count('\n', 0, m.start()) + 1,
             ' '.join(said[max(0, m.start() - AROUND):m.end() + AROUND].split()))
            for n, u, m in with_units(said) if (n, u) not in held and n not in printed]
