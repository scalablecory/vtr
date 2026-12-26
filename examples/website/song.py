"""The demo songs of the page of Contour, for make_site.py: song/credits.toml says whose they are,
what their licences ask to be said and which files they are. The page's lines and the site's
song/credits.txt are made from it, so they cannot differ."""
import html
import tomllib

from tree import ROOT, Stale

SONG = 'examples/website/song/'
WORDS = {'file', 'title', 'artist', 'album', 'url', 'license', 'license_url', 'changes'}
KEYS = WORDS | {'rate', 'rooms'}
MOST = 3_000_000  # bytes each: the repository and every visitor who asks for one carry them


def credits():
    """What credits.toml says of each song, by its keys, each a text but `rate` and `rooms`. The
    first is the one that the page's button plays."""
    path = ROOT / SONG / 'credits.toml'
    if not path.is_file():
        raise Stale('%scredits.toml is not there' % SONG)
    songs = tomllib.loads(path.read_text(encoding='utf-8')).get('song', [])
    if len(songs) != 2:
        raise Stale('%scredits.toml has %d songs, and the page goes between two'
                    % (SONG, len(songs)))
    for known in songs:
        check(known)
    return songs


def check(known):
    """Refuses a song without its file, or without something that its licence asks for."""
    if set(known) != KEYS:
        raise Stale('%scredits.toml has other names than it needs: %s'
                    % (SONG, ', '.join(sorted(set(known) ^ KEYS))))
    if empty := [name for name in sorted(WORDS) if not known[name].strip()]:
        raise Stale('%scredits.toml says nothing for %s' % (SONG, ', '.join(empty)))
    rooms = known['rooms']
    if len(rooms) != 5 or max(rooms) > 0 or sorted(rooms, reverse=True) != rooms:
        raise Stale('%scredits.toml has rooms that are not five, each 0 or less and none above '
                    'the one before: %s' % (SONG, rooms))
    data = ROOT / SONG / known['file']
    if not data.is_file():
        raise Stale('%s%s is not there' % (SONG, known['file']))
    if data.stat().st_size > MOST:
        raise Stale('%s%s has more than %d bytes' % (SONG, known['file'], MOST))


def values():
    """What the page has of them: a line for each, the first one shown."""
    lines = []
    for known in credits():
        known = {name: html.escape(str(text)) for name, text in known.items()}
        lines.append(
            '<p class="credit" data-song="song/{file}" data-rate="{rate}" data-title="{title}" '
            'data-rooms="{rooms}"{hidden}><a href="{url}">{title}</a> by {artist}, from {album}, '
            '<a rel="license" href="{license_url}">{license}</a>. {changes}</p>'
            .format(**known, hidden=' hidden' if lines else ''))
    return {'songs': '\n      '.join(lines)}


def text():
    """The text file beside the songs."""
    return '\n'.join(
        '{file}\n{title}\nby {artist}, from {album}\n{url}\n{license}: {license_url}\n{changes}\n'
        .format(**known) for known in credits())
