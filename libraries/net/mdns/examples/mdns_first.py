"""Runs mdns_first (the command given) in a network of its own, where Avahi looks for its name, its
web page and, once the program has said goodbye, for the name again."""
import atexit
import pathlib
import signal
import subprocess
import sys
import time

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402
import netns  # noqa: E402

net.enter('avahi-daemon', 'avahi-resolve', 'avahi-browse', 'dbus-daemon', 'cc', sudo=True)
net.add_device('tap0', 'tap', '192.0.2.1/24')
atexit.register(netns.Avahi('tap0').stop)
program = net.start('./mdns_first')
net.show('avahi-resolve -4 -n coffee.local')
net.show('avahi-browse -rt _http._tcp')

program.send_signal(signal.SIGINT)
if program.wait(5) != 0:
    sys.exit('Ctrl-C does not end the program well')
time.sleep(2)  # a goodbye counts after a second (RFC 6762 10.1)
gone = subprocess.run(['avahi-resolve', '-4', '-n', 'coffee.local'], capture_output=True,
                      text=True, timeout=20)
if '192.0.2.2' in gone.stdout:  # Avahi would remember the name for two minutes
    sys.exit('the program left without a goodbye')
