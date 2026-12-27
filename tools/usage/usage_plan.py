"""What the plan says of a component's usage guide: its batch in phase 12l and its item in
phase 12m. Both are read from the phase files, open or in plan/done/."""
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from plan import items as plan_items  # noqa: E402
import usage_guide  # noqa: E402

BATCHES = 'phase-12l-usage.md'
APIS = 'phase-12m-apis-from-examples.md'
SHORT = re.compile(r'^Short form\b[^:]*:((?:.+\n?)+)', re.M)
HOLDS = re.compile(r'(?<![\w-])Holds (\d): \w')
BATCH = re.compile(r'^Batch (\d+)([a-z]?)\b[^:]*:(.*)$', re.S)


def read(root, name):
    """The phase file's text and whether it is still open; ('', False) when there is none."""
    for rel, is_open in (('plan', True), ('plan/done', False)):
        f = pathlib.Path(root) / rel / name
        if f.is_file():
            return f.read_text(encoding='utf-8'), is_open
    return '', False


def top_items(text, below=True):
    """The whole text of each top-level checkbox item, on one line and without the checkbox,
    with what is listed below it or without."""
    lines = plan_items.unfenced(text.splitlines())
    starts = [it.line - 1 for it in plan_items.parse(text)]
    out = []
    for a, b in zip(starts, starts[1:] + [len(lines)]):
        body = lines[a:b]
        ends = (i for i, x in enumerate(body) if x.startswith('#') or
                (i and not below and (not x.strip() or plan_items.LIST_ITEM.match(x))))
        body = body[:next(ends, len(body))]
        out.append(re.sub(r'^\s*[-*+] \[.\] ', '', ' '.join(x.strip() for x in body)).strip())
    return out


def batches(text, components):
    """({component: batch}, [problem]) of phase 12l's batch items: each lists, after its
    colon, components in backticks, a `hal/` directory standing for every component at or
    under it. `components` is {name: directory}. Batch 0 lists none."""
    of, problems = {}, []
    for item in top_items(text, below=False):
        m = BATCH.match(item)
        if not m or m.group(1) == '0':
            continue
        batch, listed = m.group(1) + m.group(2), re.findall(r'`([^`]+)`', m.group(3))
        for token in listed:
            names = [n for n, d in components.items()
                     if n == token or (token.startswith('hal/') and
                                       (d == token or d.startswith(token + '/')))]
            if not names:
                problems.append('batch %s lists `%s`, which is no component' % (batch, token))
            for name in names:
                if name in of:
                    problems.append('`%s` is listed twice, in batch %s and batch %s'
                                    % (name, of[name], batch))
                of.setdefault(name, batch)
    return of, problems


def short_forms(text, components):
    """(the components whose guide may have the short form, [problem]): those in backticks
    in phase 12l's paragraph `Short form ...: `."""
    m = SHORT.search(text)
    listed = re.findall(r'`([^`]+)`', m.group(1)) if m else []
    return {n for n in listed if n in components}, [
        'the short form is given to `%s`, which is no component' % n
        for n in listed if n not in components]


def in_batch(batch, wanted):
    """Whether `wanted` (13, 13a) names the batch or, without a letter, all its parts."""
    return batch is not None and wanted in (batch, batch.rstrip('abcdefghijklmnopqrstuvwxyz'))


def batch_key(batch):
    return (int(re.match(r'\d+', batch).group()), batch) if batch else (10 ** 6, '')


def api_items(text, d):
    """The text of phase 12m's items for the component at d: those that link its guide."""
    link = re.compile(r'(?<![\w-])' + re.escape(d) + r'/USAGE\.md\b')
    return ' '.join(item for item in top_items(text) if link.search(item))


def api_problems(item, guide, held):
    """What the 12m item of a component lacks. `held` lists the release check's findings that
    only a change of code can end; the guide lists them too. Without an item it says all that one
    must have, and a guide that has frictions and no grade is taken for an informed demo, so that
    one run names everything."""
    grade = usage_guide.grade_of(guide)
    demo = grade == 'informed demo' or grade is None and bool(
        usage_guide.frictions(guide) + usage_guide.gaps(guide))
    out, has = [], usage_guide.squeeze(item)
    if not item:
        why = ['it is an informed demo'] if demo else []
        why += ['ratchet.json holds "%s"' % held[0]] if held else []
        if why:
            out.append('no item of phase 12m links its guide, and ' + ' and '.join(why))
    if demo:
        out += ['its 12m item lacks the friction `%s`' % code
                for code, _ in usage_guide.frictions(guide)
                if '`%s`' % usage_guide.squeeze(code) not in has]
        out += ['its 12m item lacks the gap "%s"' % gap for gap, _ in usage_guide.gaps(guide)
                if '"%s"' % usage_guide.squeeze(gap) not in has]
        broken = {p for _, p in usage_guide.frictions(guide) + usage_guide.gaps(guide)}
        holds = {int(p) for p in HOLDS.findall(item)}
        out += ['its 12m item says "Holds %d", which the guide\'s frictions break' % p
                for p in sorted(broken & holds)]
        out += ['its 12m item does not say why point %d holds: "- Holds %d: why"' % (p, p)
                for p in range(1, usage_guide.POINTS + 1) if p not in broken | holds]
        if not re.search(r'Target example: `?[\w./-]*examples/[\w.-]+', item):
            out.append('its 12m item has no "Target example: examples/x.cpp"')
    out += ['its 12m item does not list "%s" (held in ratchet.json)' % h for h in held
            if usage_guide.squeeze(h) not in has]
    return out
