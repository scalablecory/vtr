"""Runs dns_cost (the command given) in the examples' small network."""
from small_network import A, enter, run

enter({'www.example.com': [(A, '192.0.2.10')]})
run()
