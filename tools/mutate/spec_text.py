"""A mutation spec's text rewritten in place: the entries that change are rewritten where
they stand, and the rest of the file, its layout included, is kept. Shared by
`--rename-prefix` (tools/mutate/rename.py) and tools/lint/move_entries.py, which had a
copy each (tools batch 4 self-review). It imports nothing of the repository, so the lint
tool takes it without the mutate package's other modules."""
import json


def entry_spans(text):
    """[(start, end)] of each object in a spec's top-level list, in order."""
    dec, spans = json.JSONDecoder(), []
    k = text.index('[') + 1
    while True:
        while k < len(text) and text[k] in ' \t\r\n,':
            k += 1
        if k >= len(text) or text[k] == ']':
            return spans
        _, end = dec.raw_decode(text, k)
        spans.append((k, end))
        k = end


def rewrite_entry(chunk, before, after, fields):
    """The text of one entry, `chunk`, with each of `fields` whose value changed from
    `before` to `after` replaced where it is written as json.dumps writes it (with or
    without `\\u` escapes, kept as found); else the whole entry on one line."""
    for key in fields:
        if before.get(key) == after.get(key):
            continue
        for ascii_only in (False, True):
            was = '"%s": %s' % (key, json.dumps(before.get(key), ensure_ascii=ascii_only))
            if chunk.count(was) == 1:
                chunk = chunk.replace(was, '"%s": %s' % (
                    key, json.dumps(after.get(key), ensure_ascii=ascii_only)))
                break
        else:
            return json.dumps(after, ensure_ascii=False)
    return chunk


def rewrite_spec(text, changes, fields):
    """`text` (a spec's JSON list) with each of `changes`, (index, entry before, entry
    after), rewritten in place by rewrite_entry."""
    spans = entry_spans(text)
    for i, before, after in sorted(changes, key=lambda c: c[0], reverse=True):
        start, end = spans[i]
        text = text[:start] + rewrite_entry(text[start:end], before, after, fields) + text[end:]
    return text
