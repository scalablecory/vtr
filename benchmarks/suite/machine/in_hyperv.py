"""The databases' machine on Hyper-V, through the installed runner (tools/hyperv/).

WSL has no route to it. What controls it goes through relay.cpp's program on Windows, one for each
connection of ssh. The databases' own traffic does not: the servers there call the machine itself.
"""
import glob
import os
import shlex
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
sys.path[:0] = [os.path.join(ROOT, 'tools/hyperv')]
import control  # noqa: E402
import relay  # noqa: E402

RUNNER = '/mnt/c/Program Files/vtr-hyperv'
START = 120  # seconds until it has said its address; its disk is copied first
UNTIL = 'reboot: Power down', 'databases: ended', 'databases: no address'


class Machine:
    """One start of FOLDER's disk (make_disk.py), which ends after `seconds` at the latest."""

    def __init__(self, folder, cores=2, memory=2048, seconds=3600, runner=RUNNER):
        self.key = os.path.join(os.path.abspath(folder), 'key')
        self.seconds, self.runner = seconds, runner
        self.relay = relay.build(relay.pathlib.Path(folder).absolute())
        self.log = tempfile.TemporaryFile()
        self.earlier = set(self.runs('*'))
        words = [sys.executable, os.path.join(ROOT, 'tools/hyperv/hv_run.py'),
                 os.path.join(folder, 'databases.vhdx'), '--network', '--memory', str(memory),
                 '--cores', str(cores), '--seconds', str(seconds), '--runner', runner]
        for each in UNTIL:
            words += ['--until', each]
        # Not ended with us: it deletes its copy of the disk once the machine has ended.
        self.process = subprocess.Popen(words, stdin=subprocess.DEVNULL, stdout=self.log,
                                        stderr=self.log, start_new_session=True)

    def runs(self, number):
        return glob.glob(os.path.join(glob.escape(self.runner), 'out', 'r*-%s' % number,
                                      'console.txt'))

    def console(self):
        for name in set(self.runs(self.process.pid)) - self.earlier:
            with open(name, encoding='utf-8', errors='replace') as f:
                return f.read()
        return ''

    def said(self):
        """What hv_run.py printed."""
        self.log.seek(0)
        return self.log.read().decode(errors='replace')

    def control(self):
        said = control.wait_for(self.console, START, lambda: self.process.poll() is not None)
        # A program of Windows needs a folder that Windows has.
        way = 'cd %s && exec %s' % (relay.WINDOWS, shlex.join(
            [str(self.relay), str(self.seconds), 'tcp', said['address'], '22']))
        return control.Control(self.key, said['key'], ['-o', 'ProxyCommand=' + way])

    def __enter__(self):
        return self

    def __exit__(self, *_):
        """Who controls it turns it off; else it ends ten minutes after the last connection."""
        self.process.wait(self.seconds)
        self.log.close()
