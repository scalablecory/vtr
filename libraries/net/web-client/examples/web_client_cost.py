"""Runs web_client_cost against two servers, in a web of its own (small_web.py). GCC makes a frame
for each read, so these servers write in one piece what is to arrive in one."""
import small_web

small_web.enter({'http://lab.example': {'/': (200, {}, b'21.5 degrees\n')},
                 'https://www.lab.example': {'/': (200, {}, b'21.5 degrees\n')}}, tickets=0)
small_web.run()
