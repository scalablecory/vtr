"""Opens the lamp by its name, once it has one."""
import session

session.enter('192.168.1.5', card=True)
lamp = session.start()
print(lamp.stdout.readline(), end='', flush=True)  # the name, a second later
session.type_line('curl http://lamp.local:8080/porch', found='lamp')
session.type_line('curl -X PUT http://lamp.local:8080/porch/on', found='lamp')
session.type_line('curl http://lamp.local:8080/porch', found='lamp')
session.ctrl_c(lamp)
