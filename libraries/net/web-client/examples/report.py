"""Runs report against a server with a certificate of an authority that the system does not
trust, in a web of its own (small_web.py)."""
import small_web

small_web.enter({'https://our.example': {'/fridges/3': (200, {}, b'')},
                 'https://www.example': {'/fridges/3': (200, {}, b'')}})
small_web.run('ours.pem', 'https://our.example/fridges/3', '4.5')
small_web.run('ours.pem', 'https://our.example/fridges/7', '4.5')
small_web.run('ours.pem', 'https://www.example/fridges/3', '4.5')
small_web.run('ours.key', 'https://our.example/fridges/3', '4.5')
