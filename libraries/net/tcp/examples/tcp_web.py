"""Runs tcp_web (the command given) in a network of its own and visits it with curl, by the
commands that the guide tells its reader to type. Then, without a word unless it goes wrong:
visitors one after another, two at once, and one who sends more than the server keeps."""
import pathlib
import subprocess
import sys

ROOT = next(p for p in pathlib.Path(__file__).resolve().parents if (p / 'tools/netns').is_dir())
sys.path.insert(0, str(ROOT / 'tools/netns'))
import example_net as net  # noqa: E402

PAGE = 'http://192.0.2.2/'
TEXT = b'Hello from a TCP of our own.\n'


def visit(*options):
    return subprocess.Popen(['curl', '-sS', '--max-time', '20', *options, PAGE],
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE)


def expect_page(visitor, body=None):
    got = visitor.communicate(body)[0]
    if visitor.returncode != 0 or got != TEXT:
        sys.exit('curl ended with %d and got %r' % (visitor.returncode, got))


net.enter('curl')
net.add_device('tun0', 'tun', '192.0.2.1/24')
server = net.start('./tcp_web')
net.show('curl -si ' + PAGE)
net.show('curl -sS http://192.0.2.2:81/')

for _ in range(20):
    expect_page(visit())
both = [visit(), visit()]
for one in both:
    expect_page(one)
expect_page(visit('--data-binary', '@-'), bytes(100_000))
if server.poll() is not None:
    sys.exit('tcp_web has ended with %d' % server.returncode)
