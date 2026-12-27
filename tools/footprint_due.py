"""Whether what an image links changed since the last footprint diff that shows it: `footprint.py
diff --symbols TARGET` records what the changed files said when it ran (build/footprint/diffs.json),
and `check.py precheck` asks here.

A diff shows a file only when one of its images is built from it: a +0 on one that is not proves
nothing. What an image is built from is preset_reach.py's answer, from the sources and the CMake
files. A change of comments is none."""
import hashlib
import json
import os
import subprocess

import cmake_tests
import own_tests
import preset_reach
from mutate import since

RECORD = os.path.join('build', 'footprint', 'diffs.json')
KEPT = 40  # diffs, the last ones
# What says which images there are, and the presets of the diff that the note asks for.
IMAGES, PRESETS = 'kvm-x86_64', 'kvm-x86_64,qemu-aarch64'
FIRST = ('hello_web', 'web_app_uefi')  # the images asked for before others that have the file
HOSTED = ('linux-', 'windows-')


def parts(root):
    """What of the tree can be in an image: the directories of its components' code."""
    return tuple('%s/%s/' % (d, part) for d in own_tests.components(root).values()
                 if not d.startswith('examples/') for part in ('include', 'src'))


def code(path, text):
    stripped = since.without_comments(path, text)
    return text if stripped is None else stripped


def digests(root, base, changed):
    """{file of `changed` that can be in an image and whose code is not what it was at `base`: a
    digest of its code}."""
    inside, old, out = parts(root), since.text_at_commit(base, root), {}
    for f in sorted(changed):
        if not f.startswith(inside):
            continue
        try:
            with open(os.path.join(root, f), encoding='utf-8', errors='replace') as file:
                now = code(f, file.read())
        except OSError:  # deleted: what included it has changed too
            continue
        before = old(f)
        if before is None or code(f, before) != now:
            out[f] = hashlib.sha256(now.encode()).hexdigest()
    return out


def recorded(root):
    try:
        with open(os.path.join(root, RECORD), encoding='utf-8') as f:
            return json.load(f)
    except (OSError, ValueError):
        return []


def record(root, files, targets, preset):
    """Notes that the diff of `targets` on `preset` was made with `files`, digests' answer."""
    if not files or preset.startswith(HOSTED):
        return
    kept = [*recorded(root), {'files': files, 'targets': list(targets), 'preset': preset}][-KEPT:]
    path = os.path.join(root, RECORD)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + '.new', 'w', encoding='utf-8') as f:
        json.dump(kept, f, indent=1)
    os.replace(path + '.new', path)


class Images:
    """Which images of a preset are built from a file."""

    def __init__(self, root):
        listed = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard', '-z'], cwd=root,
                                capture_output=True, text=True, check=True).stdout
        self.root, self.tracked = root, {f for f in listed.split('\0') if f}
        self.read, self.users = {}, {}

    def of(self, preset, path):
        if preset not in self.read:
            it = cmake_tests.interpret(preset, self.root)
            self.read[preset] = {t: preset_reach.sources_of(it, t) for t in it.sources if any(
                self.is_image(s) for s in it.sources[t])}
        if path not in self.users:
            self.users[path] = preset_reach.users(self.root, self.tracked, [path])
        return {t for t, sources in self.read[preset].items() if sources & self.users[path]}

    def is_image(self, source):
        path = os.path.relpath(source, self.root)
        return path.startswith(('platforms/', 'examples/')) and '/tests/' not in path


def due(root, base, changed):
    """The note on the files of `changed` that images have and no diff showed as they are now, or
    None."""
    files, images, left, asked = digests(root, base, changed), None, [], set()
    if not files:
        return None
    images, before = Images(root), recorded(root)
    try:
        for f, digest in files.items():
            here = images.of(IMAGES, f)
            if here and not any(d['files'].get(f) == digest and
                                images.of(d['preset'], f) & set(d['targets']) for d in before):
                left.append(f)
                asked.add(next((t for t in FIRST if t in here), min(here)))
    except own_tests.UNREADABLE as e:
        return '[note] footprint: which images have the change is not known: %s' % str(e)[:160]
    if not left:
        return None
    return '[note] footprint: images have %d changed file(s) that no footprint diff showed as ' \
           'they are now (%s%s): tools/footprint/footprint.py diff --symbols %s -p %s' % (
               len(left), ', '.join(left[:3]), ', ...' if len(left) > 3 else '',
               ','.join(sorted(asked)[:3]), PRESETS)
