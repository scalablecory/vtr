#!/usr/bin/env python3
"""The tables of unwind-table-sizes.md from two sizes.py results: per preset and per
image, code and allocated bytes before and after, and the unwind tables.
usage: compare.py BEFORE.json AFTER.json"""
import json
import sys

with open(sys.argv[1]) as f:
    before = json.load(f)
with open(sys.argv[2]) as f:
    after = json.load(f)
by_preset = {}
for key in sorted(after):
    preset, image = key.split('/', 1)
    by_preset.setdefault(preset, []).append(key)


def total(table, keys, field):
    return sum(table[k][field] for k in keys if k in table)


print('| Preset | Images | Code before | Code after | Unwind tables | Allocated before | '
      'Allocated after | Growth |')
print('|---|---:|---:|---:|---:|---:|---:|---:|')
for preset, keys in by_preset.items():
    ab, aa = total(before, keys, 'alloc'), total(after, keys, 'alloc')
    print('| %s | %d | %d | %d | %d | %d | %d | %.1f%% |' % (
        preset, len(keys), total(before, keys, 'text'), total(after, keys, 'text'),
        total(after, keys, 'unwind'), ab, aa, 100.0 * (aa - ab) / ab))
print()
print('| Image | Code before | Code after | Unwind tables | Allocated before | Allocated after | '
      'Growth |')
print('|---|---:|---:|---:|---:|---:|---:|')
for key in sorted(after):
    old, new = before.get(key), after[key]
    if old is None:
        print('| %s | new | %d | %d | new | %d | |' % (key, new['text'], new['unwind'],
                                                       new['alloc']))
        continue
    print('| %s | %d | %d | %d | %d | %d | %.1f%% |' % (
        key, old['text'], new['text'], new['unwind'], old['alloc'], new['alloc'],
        100.0 * (new['alloc'] - old['alloc']) / old['alloc']))
