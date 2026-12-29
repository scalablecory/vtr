"""Asks for all beds at once, as the page does, in HTTP/2 and in HTTP/1.1, and counts the
connections that each took."""
import os
import tempfile

import session

ALL = ("curl --parallel %s--cacert house.pem 'https://10.0.0.7:8080/beds/[0-39]' -o /dev/null"
       " -w 'HTTP/%%{http_version}, new connections: %%{num_connects}\\n' | sort | uniq -c")

session.enter('10.0.0.7')
with tempfile.TemporaryDirectory() as here:  # the key goes with it
    os.chdir(here)
    house = session.start('10.0.0.7')
    session.type_line('openssl s_client -connect 10.0.0.7:8080 </dev/null 2>/dev/null |'
                      ' openssl x509 >house.pem')
    session.type_line('curl --cacert house.pem https://10.0.0.7:8080/beds/2')
    session.type_line(ALL % '')
    session.type_line(ALL % '--http1.1 ')
    session.ctrl_c(house)
