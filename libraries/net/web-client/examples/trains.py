"""Runs trains against a railway's web service, in a web of its own (small_web.py)."""
import small_web

TRAINS = (b'[{"to": "Rotterdam", "minutes": 4, "platform": "5b"},\n'
          b' {"to": "Groningen", "minutes": 11}]\n')

small_web.enter({'https://trains.example': {
    '/next?from=Utrecht': (200, {'Content-Type': 'application/json'}, TRAINS),
    "/next?from='s-Hertogenbosch": (200, {}, b'[]'),
    '/next?from=Den%20Haag': (200, {}, b'[{"to": "Delft", "minutes": "soon"}]')}})
for station in ('Utrecht', 'Den Haag', 'Atlantis'):
    small_web.run(station)
small_web.loses('Utrecht')
