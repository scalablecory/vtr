"""Runs web_client_cost against two servers, in a web of its own (small_web.py)."""
import small_web

small_web.enter({'http://lab.example': {'/': (200, {}, b'21.5 degrees\n')},
                 'https://www.lab.example': {'/': (200, {}, b'21.5 degrees\n')}})
small_web.run()
