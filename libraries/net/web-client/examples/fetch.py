"""Runs fetch against some servers, good and bad, in a web of its own (small_web.py)."""
import small_web


def moved(to):
    return (301, {'Location': to}, b'it has moved\n')


small_web.enter({
    'http://lab.example': {'/': (200, {}, b'21.5 degrees\n'),
                           '/old': moved('/'),
                           '/secure': moved('https://www.lab.example/')},
    'https://www.lab.example': {'/': (200, {}, b'nobody else has read this\n'),
                                '/back': moved('http://lab.example/'),
                                '/away': moved('https://false.example/')},
    'https://false.example': {'/': (200, {}, b'trust me\n')}})
for address in ('http://lab.example/', 'http://lab.example/old', 'http://lab.example/secure',
                'http://lab.example/nothing', 'https://www.lab.example/back',
                'https://www.lab.example/away', 'http://nowhere.example/', 'lab.example'):
    small_web.run(address)
small_web.loses('http://lab.example/')
