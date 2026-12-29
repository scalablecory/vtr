"""Runs lamp_report against a real PostgreSQL that has some bills."""
import lamp_server

with lamp_server.lamp_server() as both:
    both.sql("insert into bills (lamp, pieces, customer) "
             "values (1, 2, 'Mia'), (1, 1, 'Noor'), (3, 4, null);")
    lamp_server.run(both)
