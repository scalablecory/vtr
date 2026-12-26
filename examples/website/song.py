"""The demo song of the page of Contour, for make_site.py: song/credits.toml says whose it is, what
its licence asks to be said and which file it is. The page's line and the site's song/credits.txt
are made from it, so they cannot differ."""
import html
import tomllib

from tree import ROOT, Stale

SONG = 'examples/website/song/'
KEYS = {'file', 'rate', 'title', 'artist', 'artist_url', 'url', 'license', 'license_url',
        'changes'}
MOST = 6_000_000  # bytes: the repository and every visitor who presses the button carry them


def credits():
    """What credits.toml says, by its keys, each a text but `rate`."""
    path = ROOT / SONG / 'credits.toml'
    if not path.is_file():
        raise Stale('%scredits.toml is not there' % SONG)
    known = tomllib.loads(path.read_text(encoding='utf-8'))
    if set(known) != KEYS:
        raise Stale('%scredits.toml has other names than it needs: %s'
                    % (SONG, ', '.join(sorted(set(known) ^ KEYS))))
    if empty := [name for name in sorted(KEYS - {'rate'}) if not known[name].strip()]:
        raise Stale('%scredits.toml says nothing for %s' % (SONG, ', '.join(empty)))
    data = ROOT / SONG / known['file']
    if not data.is_file():
        raise Stale('%s%s is not there' % (SONG, known['file']))
    if data.stat().st_size > MOST:
        raise Stale('%s%s has more than %d bytes' % (SONG, known['file'], MOST))
    return known


def values():
    """What the page has of it."""
    known = {name: html.escape(str(text)) for name, text in credits().items()}
    return {
        'song_file': 'song/' + known['file'], 'song_rate': known['rate'],
        'song_title': known['title'],
        'song': '<a href="{url}">{title}</a> by <a href="{artist_url}">{artist}</a>, '
                '<a rel="license" href="{license_url}">{license}</a>. {changes}'.format(**known),
    }


def text():
    """The text file beside the song."""
    return ('{title}\nby {artist}, {artist_url}\n{url}\n\n{license}: {license_url}\n\n'
            '{changes}\n').format(**credits())
