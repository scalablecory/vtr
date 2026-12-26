"""Runs mail_hello against mail servers, a good one and others, in a network of its own
(web-client's small_web.py)."""
import pathlib
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'libraries/net/web-client/examples'))
import small_web  # noqa: E402


def imap(heard, said):
    said.write(b'* OK [CAPABILITY IMAP4rev1] Lettuce ready.\r\n')
    tag = heard.readline().split()[0]
    said.write(b'* BYE Until tomorrow.\r\n' + tag + b' OK Logout completed.\r\n')


small_web.enter({'imaps://imap.example': imap, 'imaps://false.example': imap,
                 'http://www.example': {}})
for server in ('imap.example', 'false.example', 'www.example', 'nowhere.example'):
    small_web.run(server)
