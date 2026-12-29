"""Runs sessions with a real memcached, and then without."""
import re

import typed

with typed.server() as at:
    mia = typed.run(at, 'in', 'Mia')
    typed.run(at, 'who', mia)
    typed.run(at, 'out', mia)
    typed.run(at, 'who', mia)
    noor = typed.run(at, 'in', 'Noor')
    assert re.fullmatch('[0-9a-f]{32}', mia) and re.fullmatch('[0-9a-f]{32}', noor) and mia != noor
    at.pause()
    typed.run(at, 'out', noor, note='memcached is stuck')
