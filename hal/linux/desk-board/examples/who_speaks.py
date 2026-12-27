"""Runs who_speaks (the command given) in a network of its own, and asks for somebody there."""
import pathlib
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402

net.enter('ping')
net.show('sysctl -q net.ipv6.conf.default.disable_ipv6=1')
net.add_device('tap0', 'tap', '10.0.0.1/24')
listener = net.start('./who_speaks', ready=False)
net.show('sleep 1')
net.show('ping -c 1 -W 0.310.0.0.9 | grep -o "1 packets.*received"')
net.hear(listener)
net.end(listener)
