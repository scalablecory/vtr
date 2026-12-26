"""Turns the lamp on, asks for what is not there, starts a second program that wants the port, and
ends the first one."""
import session

session.enter()
lamp = session.start()
session.type_line('curl localhost:8080/porch')
session.type_line('curl -X PUT localhost:8080/porch/on')
session.type_line('curl localhost:8080/porch')
session.type_line('curl localhost:8080/cellar')
session.type_line('./porch_lamp')
session.ctrl_c(lamp)
