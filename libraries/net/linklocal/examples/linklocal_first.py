"""Runs linklocal_first (the command given) in a network of its own, where Linux has the address
that it asks for first. Linux then pings the one that it has chosen instead."""
import pathlib
import signal
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402

TAKEN = '169.254.195.236'  # it follows from the card's number

net.enter('ping')
net.add_device('tap0', 'tap', TAKEN + '/16')
program = net.start('./linklocal_first')
line = program.stdout.readline().decode()  # after seven to nine seconds
print(line, end='', flush=True)
address = line.split()[-1]
if address == TAKEN:
    sys.exit('two machines have one address')
net.show('ping -c 1 ' + address)

program.send_signal(signal.SIGTERM)  # mdns_first gets the other one
if program.wait(5) != 0:
    sys.exit('kill does not end the program well')
