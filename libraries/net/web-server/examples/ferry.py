"""Buys two seats, then 100 at once from connections of their own, and ends the server."""
import session

session.enter()
ferry = session.start()
session.type_line('curl localhost:8080/seats')
session.type_line('curl -X POST localhost:8080/seats')
session.type_line('curl -X POST localhost:8080/seats')
session.type_line('seq 100 | xargs -P 20 -n 1 curl -s -X POST localhost:8080/seats'
                  ' | grep -o seat | wc -l')
session.type_line('curl localhost:8080/seats')
session.ctrl_c(ferry)
