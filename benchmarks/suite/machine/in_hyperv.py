"""The databases' machine on Hyper-V, through the installed runner (tools/hyperv/).

WSL has no route to it. What controls it goes through relay.cpp's program on Windows, one for each
connection of ssh. The databases' own traffic does not: the servers there call the machine itself.
"""
import glob
import os
import pathlib
import shlex
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
sys.path[:0] = [HERE, os.path.join(ROOT, 'tools/hyperv')]
import control  # noqa: E402
import hv_run  # noqa: E402
import relay  # noqa: E402

RELAY = pathlib.Path(ROOT, 'build/databases-relay')
START = 120  # seconds until it has said its address; its disk is copied first
END = 60  # seconds from the word to end until Hyper-V has deleted it
ALONE = 600 + END  # the same for one that nobody can tell (machine.PATIENCE)
UNTIL = 'reboot: Power down', 'databases: ended', 'databases: no address'


def way_in(program, seconds, address):
    """The ProxyCommand that leads to ssh there. ssh puts `exec` before these words, so they are
    one command; a program of Windows needs a folder that Windows has."""
    words = shlex.join([str(program), str(seconds), 'tcp', address, '22'])
    return shlex.join(['sh', '-c', 'cd %s && exec %s' % (shlex.quote(relay.WINDOWS), words)])


class Machine:
    """One start of FOLDER's disk (make_disk.py) as `machine`, one of hv_run.MACHINES. It ends
    after `seconds` at the latest."""

    def __init__(self, folder, cores=2, memory=2048, seconds=3600, machine='vtr-databases'):
        self.key = os.path.join(os.path.abspath(folder), 'key')
        self.seconds, self.machine, self.way = seconds, machine, None
        self.runner = hv_run.MACHINES[machine][0]
        # Not into `folder`: another checkout's run may be starting the one that is there.
        self.relay = relay.build(RELAY)
        self.log = tempfile.TemporaryFile()
        self.earlier = set(self.runs('*'))
        words = [sys.executable, os.path.join(ROOT, 'tools/hyperv/hv_run.py'),
                 os.path.join(folder, 'databases.vhdx'), '--network', '--memory', str(memory),
                 '--cores', str(cores), '--seconds', str(seconds), '--machine', machine]
        for each in UNTIL:
            words += ['--until', each]
        try:
            # Not ended with us: it deletes its copy of the disk once the machine has ended.
            self.process = hv_run.started(words, machine, stdin=subprocess.DEVNULL,
                                          stdout=self.log, stderr=self.log, start_new_session=True)
        except hv_run.Busy as why:
            raise control.database.Missing(str(why)) from why

    def runs(self, number):
        return glob.glob(os.path.join(glob.escape(str(self.runner)), 'out', 'r*-%s' % number,
                                      'console.txt'))

    def console_file(self):
        """Empty before it is there."""
        return next(iter(set(self.runs(self.process.pid)) - self.earlier), '')

    def console(self):
        if not (name := self.console_file()):
            return ''
        with open(name, encoding='utf-8', errors='replace') as f:
            return f.read()

    def said(self):
        """What hv_run.py printed."""
        self.log.seek(0)
        return self.log.read().decode(errors='replace')

    def control(self):
        """Once the machine has said its address and its key."""
        try:
            said = control.wait_for(self.console, START, lambda: self.process.poll() is not None)
        except control.Lost as why:
            if self.process.poll() == hv_run.IN_USE:
                raise control.database.Missing(hv_run.words_in(self.said())) from why
            raise
        self.way = control.Control(self.key, said['key'], [
            '-o', 'ProxyCommand=' + way_in(self.relay, self.seconds, said['address'])])
        return self.way

    def __enter__(self):
        return self

    def __exit__(self, _, why, __):
        """Turns it off and waits until it is gone, since the next one can only start then. Says at
        once why somebody waits here for minutes. One that has not begun never begins: hv_run.py
        ends then, and takes its copy of the disk away."""
        if self.process.poll() is None and not hv_run.began(self.runner, self.process.pid,
                                                            self.earlier):
            self.process.terminate()
            self.process.wait()
        told = self.way is not None and self.way.close(turn_off=True)
        ended = control.told(self.console()).get('ended:')
        if ended:
            print('suite: the databases\' machine turned itself off: ' + ended, file=sys.stderr)
        elif not told and self.process.poll() is None:
            print('suite: %s\nsuite: the databases\' machine cannot be told to end. It does so by'
                  ' itself ten minutes after its last connection: waiting for that'
                  % (why or 'no connection to it'), file=sys.stderr, flush=True)
        try:
            self.process.wait(END if told else ALONE)
        except subprocess.TimeoutExpired:
            print('suite: the databases\' machine did not end; Hyper-V ends it %d minutes after its'
                  ' start' % (self.seconds // 60), file=sys.stderr)
        self.log.close()
