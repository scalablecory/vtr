"""Runs ntp_first (the command given) against the examples' time servers."""
from time_servers import enter, run

enter()
run('127.0.0.1')
run('127.0.0.2')
run('127.0.0.3')
run('127.0.0.4')
run('time.example.com')
