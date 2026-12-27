"""What an example has to refuse, on its input and on a full disk, for its driver (a script of
`vtr_example(... DRIVER x.py)`). Prints nothing, and ends the driver when the example is wrong.

    example_trouble.refuses([sys.argv[1]], b'', b'12.5\\nx\\n')   # with a word on stderr
    example_trouble.reports_lost_output([sys.argv[1]], b'12.5\\n')

Its users are the drivers that import it, dns's small_network.py for the examples with a network
among them."""
import os
import subprocess
import sys


def refused(command, what, **streams):
    p = subprocess.run(command, stderr=subprocess.PIPE, timeout=30, **streams)
    if p.returncode != 1 or not p.stderr:
        sys.exit('%s: status %d, and %d bytes on stderr' % (what, p.returncode, len(p.stderr)))


def refuses(command, *inputs):
    """The example has to end with 1 and say why, for each of the inputs."""
    for given in inputs:
        refused(command, 'the input %r' % given[-40:], input=given, stdout=subprocess.DEVNULL)


def reports_lost_output(command, given=b''):
    """The same for an output that a full disk does not take. Windows has no such file."""
    if os.path.exists('/dev/full') and not command[0].endswith('.exe'):
        with open('/dev/full', 'wb') as full:
            refused(command, 'output to a full disk', input=given, stdout=full)
