"""Runs trains against a railway's web service, in a web of its own (small_web.py)."""
import small_web

TRAINS = (b'[{"number": 2865, "to": "Rotterdam", "minutes": 4, "operator": "NS"},\n'
          b' {"number": 547, "to": "Groningen", "minutes": 11}]\n')

small_web.enter({'https://trains.example': {
    '/next?from=Utrecht': (200, {'Content-Type': 'application/json'}, TRAINS),
    '/trains/2865': (200, {'Content-Type': 'application/json'}, b'{"platform": "11b"}\n'),
    '/trains/547': (200, {'Content-Type': 'application/json'}, b'{"platform": "7"}\n'),
    "/next?from='s-Hertogenbosch": (200, {}, b'[]'),
    '/next?from=Den%20Haag': (200, {}, b'[{"number": 5, "to": "Delft", "minutes": "soon"}]')}})
for station in ('Utrecht', 'Den Haag', 'Atlantis'):
    small_web.run(station)
small_web.loses('Utrecht')
