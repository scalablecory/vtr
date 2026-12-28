"""Runs upload against a server that takes a photo and one that does not, in a web of its own
(small_web.py)."""
import small_web

small_web.enter({'https://photos.example': {'/garden': (201, {}, b'thank you\n'),
                                            '/stamps': (403, {}, b'only stamps, please\n')}})
small_web.has_file('garden.jpg', bytes(range(256)) * 4096)  # 1 MiB
small_web.run('https://photos.example/garden', 'garden.jpg')
small_web.run('https://photos.example/stamps', 'garden.jpg')
small_web.run('https://photos.example/garden', 'gardn.jpg')
