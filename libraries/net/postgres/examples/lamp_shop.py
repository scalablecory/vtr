"""Runs lamp_shop against a real PostgreSQL: a list, sales, and what goes wrong."""
import lamp_server

with lamp_server.lamp_server() as both:
    lamp_server.run(both)
    lamp_server.run(both, 'sell', '1', '2', 'Mia')
    lamp_server.run(both, 'sell', '2', '3', 'Noor')
    both.sql('revoke insert on bills from shop;')
    lamp_server.run(both, 'sell', '1', '1', 'Noor', note='it may not write bills any more')
    lamp_server.run(both)
    lamp_server.run(both, password='guess', note='with another password')
