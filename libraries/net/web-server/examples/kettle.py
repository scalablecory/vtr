"""Warms the kettle's water by three degrees, asks for what it cannot do, and switches it off."""
import session

session.enter()
kettle = session.start()
session.type_line('curl localhost:8080/kettle')
session.type_line("""curl -X PUT --json '{"wanted": 23}' localhost:8080/kettle""")
session.wait_for('localhost:8080/kettle', '"celsius":23')
session.type_line('curl localhost:8080/kettle')
session.type_line("""curl -X PUT --json '{"wanted": 120}' localhost:8080/kettle""")
session.ctrl_c(kettle)
