"""Where the programs of others are that the suite runs: PostgreSQL, memcached, Rust and MsQuic.

They are the system's own, as its packages put them (plan/briefs/linux-baseline.md, "What it
needs"). But where the suite's folder (database.folder()) holds `debs`, they come from there: that
is Ubuntu's packages taken apart, as on the PC. The services of the packages are not used.
Nothing is installed here.
"""
import glob
import os
import re
import shutil
import subprocess
import sys

SYSTEM = '/'  # a test has its own
POSTGRES = 16  # or newer
RUST = '1.101.0'
QUIC = 'libmsquic.so.2'
# Loads it as .NET does, and says which file that was.
LOADED = '''import ctypes
ctypes.CDLL('%s')
with open('/proc/self/maps') as maps:
    print(next(line.split(None, 5)[5] for line in maps if '%s' in line), end='')''' % (QUIC, QUIC)


class Installed:
    """`folder` is the suite's own. What is not there is None."""

    def __init__(self, folder):
        self.folder = folder
        debs = os.path.join(folder, 'debs')
        self.is_own = os.path.isdir(debs)
        root = debs if self.is_own else SYSTEM
        self.libraries = os.path.join(root, 'usr/lib/x86_64-linux-gnu')
        self.memcached = there(os.path.join(root, 'usr/bin/memcached'))
        # By the server: a newer client may stand there alone.
        found = [(int(name), program)
                 for program in glob.glob(os.path.join(root, 'usr/lib/postgresql/*/bin/postgres'))
                 if (name := program.split('/')[-3]).isdigit() and int(name) >= POSTGRES]
        self.version, self.postgres = max(found, default=(None, None))
        self.share = os.path.join(root, 'usr/share/postgresql/%s' % self.version)

    def environment(self):
        return {'LD_LIBRARY_PATH': self.libraries} if self.is_own else {}

    def cargo(self):
        """The words that run it, none without this compiler, and what they need in their
        environment."""
        if self.is_own:
            program = there(os.path.join(self.folder, 'cargo/bin/cargo'))
            more = {'RUSTUP_HOME': os.path.join(self.folder, 'rustup'),
                    'CARGO_HOME': os.path.join(self.folder, 'cargo')}
        else:
            program, more = shutil.which('cargo') if has_rust() else None, {}
        return [program, '+' + RUST] if program else [], more

    def quic(self):
        """The file of MsQuic."""
        if self.is_own:
            return there(os.path.join(self.libraries, QUIC))
        said = subprocess.run([sys.executable, '-c', LOADED], capture_output=True, text=True,
                              check=False)
        return said.stdout.strip() or None


def there(path):
    return path if os.path.exists(path) else None


def has_rust():
    """Whether rustup has this compiler. Cargo is not asked, since it might fetch it."""
    try:
        said = subprocess.run(['rustup', 'toolchain', 'list'], capture_output=True, text=True,
                              check=False).stdout
    except OSError:
        return False
    return re.search(r'^%s(-| |$)' % re.escape(RUST), said, re.M) is not None


def quic_version(file):
    """As its name has it: libmsquic.so.2.6.0."""
    return os.path.basename(os.path.realpath(file)).partition('.so.')[2]
