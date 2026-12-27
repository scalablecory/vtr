"""Asks the lamp from another address than the loopback one, over https: a client that does not
know the certificate, one that was given it, and the same one after a restart."""
import os
import tempfile

import session

session.enter('10.0.0.7')
with tempfile.TemporaryDirectory() as here:  # the key goes with it
    os.chdir(here)
    lamp = session.start('10.0.0.7')
    session.type_line('curl http://10.0.0.7:8080/porch')
    session.type_line('curl https://10.0.0.7:8080/porch 2>&1 | head -1')
    session.type_line('openssl s_client -connect 10.0.0.7:8080 </dev/null 2>/dev/null |'
                      ' openssl x509 >porch.pem')
    session.type_line('curl --cacert porch.pem https://10.0.0.7:8080/porch')
    session.ctrl_c(lamp)
    lamp = session.start('10.0.0.7')
    session.type_line('curl --cacert porch.pem https://10.0.0.7:8080/porch')
    session.type_line('ls -l porch.key | cut -c1-10')
    session.ctrl_c(lamp)
