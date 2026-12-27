"""Runs dns_first (the command given) in the examples' small network."""
from small_network import A, AAAA, CNAME, enter, loses, run

enter({
    'www.example.com': [(CNAME, 'web.example.com')],
    'web.example.com': [(A, '192.0.2.10'), (A, '192.0.2.11')],
    'ipv6-only.example.com': [(AAAA, '2001:db8::10')],
})
run('www.example.com')
run('nowhere.example.com', 'ipv6-only.example.com', 'www..com')
run('192.0.2.53')
loses('www.example.com')
