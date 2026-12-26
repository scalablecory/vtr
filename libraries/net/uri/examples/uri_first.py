#!/usr/bin/env python3
"""Runs uri_first (the command given) on the links of a mail, and on those of a saved page."""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from example_wav import folder, show  # noqa: E402

LINKS = """\
https://www.mybank.example@login.example/account
http://[2001:db8::7]:8080/status
/news/today.html
mailto:ann@example.com
https:/login.example/account
localhost:8080/status
https://example.com/my report.pdf
https://ann:secret@example.com/100%
"""
PAGE = """\
<p>Dear customer, <a href="https://www.mybank.example.accounts.example/login">log in at
www.mybank.example</a> today, or <a href="https://help.example/?id=7&amp;from=mail">ask</a>.</p>
"""

with folder():
    pathlib.Path('links.txt').write_text(LINKS, encoding='utf-8', newline='\n')
    pathlib.Path('page.html').write_text(PAGE, encoding='utf-8', newline='\n')
    status = show('./uri_first < links.txt')
    status |= show("""grep -oE 'https?://[^" <>]+' page.html | ./uri_first""")
sys.exit(status)
