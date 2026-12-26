"""Turns the lamp of porch_lamp on and off, in a network of this process alone, and ends the
program with Ctrl-C. A second program that wants the port says so."""
import http.client
import pathlib
import signal
import subprocess
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import netns  # noqa: E402


def ask(method, path):
    connection = http.client.HTTPConnection('127.0.0.1', 8080, timeout=20)
    connection.request(method, path)
    answer = connection.getresponse()
    text = f'{answer.status} {answer.reason}, "{answer.read().decode().strip()}"'
    print(f'  {method} {path}: {text}')
    connection.close()


netns.reexec_in_netns()
netns.sh('ip', 'link', 'set', 'lo', 'up')
with subprocess.Popen(sys.argv[1:], stdout=subprocess.PIPE, text=True) as lamp:
    print(lamp.stdout.readline(), end='')  # it serves when it says so
    ask('GET', '/porch')
    ask('PUT', '/porch/on')
    ask('GET', '/porch')
    ask('GET', '/cellar')
    second = subprocess.run(sys.argv[1:], stderr=subprocess.PIPE, text=True, timeout=20)
    print(f'a second one: {second.stderr}', end='')
    lamp.send_signal(signal.SIGINT)
    print(lamp.stdout.read(), end='', flush=True)
sys.exit(lamp.returncode)
