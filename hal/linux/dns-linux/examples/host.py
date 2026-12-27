"""Runs host (the command given) in dns's small network, with a printer in /etc/hosts and
example.com as the search domain; then with the settings of a container in Kubernetes; then
with a first name server that is dead, and says how long that took in whole seconds."""
import pathlib
import sys
import time

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'libraries/net/dns/examples'))
from small_network import A, enter, loses, put_file, run  # noqa: E402

enter({
    'www.example.com': [(A, '192.0.2.10')],
    'mail.example.com': [(A, '192.0.2.25')],
    'shop.example.com': [(A, '192.0.2.30')],
    'db.shop.svc.cluster.local': [(A, '192.0.2.40')],
})
put_file('/etc/hosts', '127.0.0.1 localhost\n192.0.2.77 printer.office printer\n')
put_file('/etc/resolv.conf', 'nameserver 127.0.0.1\nsearch example.com\n')
run('localhost', 'printer', 'shop', 'www.example.com', 'nowhere.example.com', 'grinder.local',
    status=1)
loses('www.example.com')

# As Kubernetes writes it for a pod of the namespace `web`.
put_file('/etc/resolv.conf', 'nameserver 127.0.0.1\n'
         'search web.svc.cluster.local svc.cluster.local cluster.local\noptions ndots:5\n')
run('db.shop', 'db.shop.svc.cluster.local', 'www.example.com', 'grinder.local', status=1)

put_file('/etc/resolv.conf', 'nameserver 127.0.0.9\nnameserver 127.0.0.1\n')
for names in (['www.example.com'], ['www.example.com', 'mail.example.com'],
              ['www.example.com', 'mail.example.com', 'shop.example.com']):
    start = time.monotonic()
    run(*names)
    print(f'({int(time.monotonic() - start)} s)', flush=True)
