"""Buys tickets, and asks for what the box office has to refuse."""
import session

session.enter()
office = session.start()
session.type_line('curl localhost:8080/plays/0')
session.type_line("""curl --json '{"seats": 2}' localhost:8080/plays/0/tickets""")
session.type_line("""curl --json '{"seats": 2}' localhost:8080/plays/0/tickets""")
session.type_line("""curl --json '{"seats": 2}' localhost:8080/plays/1/tickets""")
session.type_line("""curl --json '{"seats": "two"}' localhost:8080/plays/0/tickets""")
session.type_line('curl localhost:8080/films')
session.ctrl_c(office)
