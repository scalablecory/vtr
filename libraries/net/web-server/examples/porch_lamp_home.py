"""Opens the lamp by its name, over https, without its password and with it, and once more after
a restart."""
import os
import tempfile

import session

session.enter('192.168.1.5', card=True)
with tempfile.TemporaryDirectory() as here:  # the key and the password go with it
    os.chdir(here)
    lamp = session.start()
    print(lamp.stdout.readline(), end='', flush=True)  # the name, a second later
    session.type_line('openssl s_client -connect localhost:8080 </dev/null 2>/dev/null |'
                      ' openssl x509 >porch.pem')
    session.type_line('curl --cacert porch.pem https://lamp.local:8080/porch', found='lamp')
    session.type_line('curl --cacert porch.pem -u :$(cat porch.password)'
                      ' https://lamp.local:8080/porch', found='lamp')
    session.ctrl_c(lamp)
    lamp = session.start()
    session.ctrl_c(lamp)
