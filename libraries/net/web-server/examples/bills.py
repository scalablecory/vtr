"""Asks for the prices, then for a bill as two customers, as nobody and with a wrong token."""
import session

session.enter()
shop = session.start()
session.type_line('curl localhost:8080/prices')
session.type_line('curl -H "Authorization: Bearer q8Zr2vLw" localhost:8080/me/bill')
session.type_line('curl -H "Authorization: Bearer m3Xk9tPb" localhost:8080/me/bill')
session.type_line('curl localhost:8080/me/bill')
session.type_line('curl -H "Authorization: Bearer q8Zr2vL" localhost:8080/me/bill')
session.ctrl_c(shop)
