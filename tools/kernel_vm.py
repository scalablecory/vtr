#!/usr/bin/env python3
"""Run a host command under another installed Linux kernel, in a QEMU/KVM machine.

    tools/kernel_vm.py (--kernel VMLINUZ | --ci-kernel) [--cpus N] [--mem MIB] [--root]
                       [--timeout S] -- CMD [ARGS...]

For a failure only one kernel shows (io_uring timing differs between 6.14, the GitHub runners'
kernel, and 7.0): boots VMLINUZ with an initramfs holding tools/kernel_vm/init.c (compiled static at
run time into ~/.cache/vtr/kernel_vm/, keyed by its text) and the 9p, 9pnet, 9pnet_virtio, netfs and
overlay modules of that kernel (`/lib/modules/<ver>`, <ver> taken from the vmlinuz name; modules
built in are skipped). The modules go in as they are when the kernel loads compressed ones itself
(CONFIG_MODULE_DECOMPRESS in /boot/config-<ver>); otherwise .gz and .xz are decompressed here and
.zst is refused. The guest's root is the host's `/`, read-only over 9p under a tmpfs overlay, so
host-built binaries run at their host paths; writes land in the overlay and vanish with the machine.
CMD runs in the current directory as the calling user (setpriv, with that user's groups, HOME and
USER) unless --root: root over 9p gets EACCES where the host's user does not. Its stdin is
/dev/null; its output, and the console's non-kernel lines, are printed as they come.

--ci-kernel picks the newest installed /boot/vmlinuz-6.14.*. The exit status is CMD's (128
+ the signal for a killed command, 127 when it cannot be run); 124 when --timeout (seconds,
default 1800) expires, 125 when the machine stopped without reporting one (a panic, a
module that would not load). x86_64 hosts with /dev/kvm only; QEMU is the pinned build
(qemu_run.qemu_binary, decision 0049).
"""
import argparse
import gzip
import hashlib
import io
import lzma
import os
import pwd
import re
import subprocess
import sys
import tempfile
import threading

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
INIT_SOURCE = os.path.join(ROOT, 'tools', 'kernel_vm', 'init.c')
# The modules init.c loads for the 9p root and its overlay; their dependencies come along.
MODULES = ('9p', '9pnet_virtio', 'overlay')
CI_SERIES = '6.14'
# Mirrored in init.c (its report() line and init_failed): change both.
STATUS = re.compile(rb'kernel_vm status (\d+)')
INIT_FAILED = 125
TIMED_OUT = 124
# A kernel log line on the console (CONFIG_PRINTK_TIME): "[    1.234567] ...".
KERNEL_LINE = re.compile(r'^\[\s*\d+\.\d+\] ')
GUEST_PATH = '/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin'


def kernel_version(vmlinuz):
    """The release of a /boot/vmlinuz-<release> file (a symlink is followed)."""
    name = os.path.basename(os.path.realpath(vmlinuz))
    if not name.startswith('vmlinuz-') or len(name) == len('vmlinuz-'):
        sys.exit('kernel_vm: %s is not named vmlinuz-<release>' % vmlinuz)
    return name[len('vmlinuz-'):]


def _release_key(release):
    return [int(p) if p.isdigit() else p for p in re.split(r'[.-]', release)]


def ci_kernel(boot='/boot'):
    """The newest installed vmlinuz of the CI series, by version, not by text."""
    found = [f for f in os.listdir(boot)
             if f.startswith('vmlinuz-%s.' % CI_SERIES) or f == 'vmlinuz-' + CI_SERIES]
    if not found:
        sys.exit('kernel_vm: no %s/vmlinuz-%s.* installed (linux-image-%s.*-generic)'
                 % (boot, CI_SERIES, CI_SERIES))
    return os.path.join(boot, max(found, key=lambda f: _release_key(f[len('vmlinuz-'):])))


def _module_name(path):
    base = os.path.basename(path)
    return base[:base.index('.ko')].replace('-', '_')


def module_files(moddir, names=MODULES):
    """The module files `names` need, dependencies before their users, as absolute paths;
    a module the kernel has built in (modules.builtin) is left out."""
    deps, where = {}, {}
    with open(os.path.join(moddir, 'modules.dep')) as f:
        for line in f:
            if ':' not in line:
                continue
            path, rest = line.split(':', 1)
            name = _module_name(path)
            where[name] = os.path.join(moddir, path)
            deps[name] = [_module_name(d) for d in rest.split()]
    builtin = set()
    builtin_file = os.path.join(moddir, 'modules.builtin')
    if os.path.exists(builtin_file):
        with open(builtin_file) as f:
            builtin = {_module_name(line.strip()) for line in f if '.ko' in line}
    order = []

    def visit(name, chain):
        if name in order or name in builtin:
            return
        if name not in where:
            sys.exit('kernel_vm: module %s is not in %s/modules.dep' % (name, moddir))
        if name in chain:
            sys.exit('kernel_vm: modules.dep has a cycle through %s' % name)
        for d in deps[name]:
            visit(d, chain + [name])
        order.append(name)
    for n in names:
        visit(_module_name(n + '.ko'), [])
    return [where[n] for n in order]


def kernel_decompresses(release, boot='/boot'):
    """Whether the kernel loads compressed modules itself (CONFIG_MODULE_DECOMPRESS in
    /boot/config-<release>); False when that file is missing."""
    try:
        with open(os.path.join(boot, 'config-' + release)) as f:
            return any(line.strip() == 'CONFIG_MODULE_DECOMPRESS=y' for line in f)
    except FileNotFoundError:
        return False


def module_payload(path, decompresses):
    """A module as the initramfs holds it: (file name, bytes). A kernel that decompresses
    modules gets the file as it is (init.c loads a name not ending in .ko with
    MODULE_INIT_COMPRESSED_FILE); otherwise .ko.gz and .ko.xz are decompressed here, and
    .ko.zst is refused (Python before 3.14 has no zstd)."""
    with open(path, 'rb') as f:
        data = f.read()
    name = _module_name(path)
    ext = os.path.basename(path)[os.path.basename(path).index('.ko'):]
    if ext == '.ko' or decompresses:
        return name + ext, data
    if ext == '.ko.gz':
        return name + '.ko', gzip.decompress(data)
    if ext == '.ko.xz':
        return name + '.ko', lzma.decompress(data)
    sys.exit('kernel_vm: %s is compressed as %s, which this kernel does not load itself '
             '(no CONFIG_MODULE_DECOMPRESS=y in its /boot/config-*) and Python cannot '
             'decompress' % (path, ext))


def cpio_newc(entries):
    """An uncompressed cpio archive in the newc format the kernel unpacks (its
    Documentation/driver-api/early-userspace/buffer-format.rst). `entries` are (name, mode,
    data) with mode's file-type bits set; a character device's data is (major, minor)."""
    out = io.BytesIO()

    def put(ino, name, mode, body, rdev=(0, 0)):
        name_bytes = name.encode() + b'\0'
        fields = (ino, mode, 0, 0, 1, 0, len(body), 0, 0, rdev[0], rdev[1],
                  len(name_bytes), 0)
        out.write(b'070701' + b''.join(b'%08X' % v for v in fields))
        out.write(name_bytes)
        out.write(b'\0' * (-out.tell() % 4))
        out.write(body)
        out.write(b'\0' * (-out.tell() % 4))
    for ino, (name, mode, data) in enumerate(entries, 1):
        if mode & 0o170000 == 0o020000:
            put(ino, name, mode, b'', data)
        else:
            put(ino, name, mode, data or b'')
    put(0, 'TRAILER!!!', 0, b'')
    return out.getvalue()


def spec(cwd, env, argv):
    """/spec for init.c: the working directory, the environment words up to an empty
    word, then argv, each NUL-terminated (init.c's run() reads it)."""
    words = [cwd, *('%s=%s' % kv for kv in env), '', *argv]
    for w in words:
        if '\0' in w:
            sys.exit('kernel_vm: %r holds a NUL' % w)
    return b''.join(w.encode() + b'\0' for w in words)


def guest_command(argv, user):
    """CMD as the guest runs it, and its environment: through setpriv as `user` (a
    pwd.struct_passwd), or as it is for root (user None)."""
    if user is None:
        return list(argv), [('PATH', GUEST_PATH), ('HOME', '/root'), ('USER', 'root'),
                            ('LANG', 'C.UTF-8'), ('TERM', 'dumb')]
    return (['setpriv', '--reuid=%d' % user.pw_uid, '--regid=%d' % user.pw_gid,
             '--init-groups', '--', *argv],
            [('PATH', GUEST_PATH), ('HOME', user.pw_dir), ('USER', user.pw_name),
             ('LANG', 'C.UTF-8'), ('TERM', 'dumb')])


def initramfs(init, modules, spec_bytes):
    """The gzipped initramfs: /init, /spec, /dev/console and /mods/NN-<file name> (NN keeps
    `modules`' order, which init.c loads by name). `modules` are module_payload()'s
    (file name, bytes)."""
    entries = [('dev', 0o040755, None), ('dev/console', 0o020600, (5, 1)),
               ('mods', 0o040755, None), ('init', 0o100755, init),
               ('spec', 0o100644, spec_bytes)]
    for i, (file_name, data) in enumerate(modules):
        entries.append(('mods/%02d-%s' % (i, file_name), 0o100644, data))
    return gzip.compress(cpio_newc(entries), compresslevel=1)


def cache_dir():
    base = os.environ.get('XDG_CACHE_HOME') or os.path.expanduser('~/.cache')
    return os.path.join(base, 'vtr', 'kernel_vm')


def build_init(source=INIT_SOURCE, cache=None, cc='/usr/bin/gcc'):
    """init.c compiled static, cached by the hash of its text and the compiler's path. A
    new build deletes the cache's other init-<hash> files (not another run's
    init-<hash>.<pid> still being written)."""
    with open(source, 'rb') as f:
        text = f.read()
    key = hashlib.sha256(text + cc.encode()).hexdigest()[:16]
    cache = cache or cache_dir()
    exe = os.path.join(cache, 'init-' + key)
    if not os.path.exists(exe):
        os.makedirs(cache, exist_ok=True)
        tmp = exe + '.%d' % os.getpid()
        p = subprocess.run([cc, '-static', '-O2', '-s', '-Wall', '-Wextra', '-Werror',
                            '-o', tmp, source], capture_output=True, text=True)
        if p.returncode != 0:
            sys.exit('kernel_vm: compiling %s failed:\n%s' % (source, p.stderr))
        os.replace(tmp, exe)
        for old in os.listdir(cache):
            if old.startswith('init-') and '.' not in old and old != 'init-' + key:
                os.remove(os.path.join(cache, old))
    with open(exe, 'rb') as f:
        return f.read()


def qemu_command(qemu, kernel, image, status_path, cpus, mem_mib):
    """The QEMU line: KVM, the console on stdio, the status port in a file, the host's /
    read-only as the 9p tag init.c mounts."""
    return [qemu, '-machine', 'q35,accel=kvm', '-cpu', 'host', '-smp', str(cpus),
            '-m', str(mem_mib), '-nodefaults', '-display', 'none', '-no-reboot',
            '-chardev', 'stdio,id=console,signal=off', '-serial', 'chardev:console',
            '-serial', 'file:' + status_path,
            '-kernel', kernel, '-initrd', image,
            '-virtfs', 'local,path=/,mount_tag=host,security_model=none,readonly=on',
            '-append', 'console=ttyS0 quiet loglevel=3 panic=-1']


def console_line(raw):
    """A console line as printed: carriage returns dropped; None for a kernel line."""
    line = raw.decode(errors='replace').replace('\r', '')
    return None if KERNEL_LINE.match(line) else line


def exit_status(status_text, timed_out):
    """kernel_vm.py's exit status from the status port's text."""
    if timed_out:
        return TIMED_OUT
    m = STATUS.search(status_text)
    return int(m.group(1)) if m else INIT_FAILED


def boot(cmd, status_path, timeout_s, out=sys.stdout):
    """Runs QEMU, printing the console's lines; the exit status of the guest command."""
    p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT)
    expired = threading.Event()

    def expire():
        expired.set()
        p.kill()
    timer = threading.Timer(timeout_s, expire)
    timer.start()
    try:
        for raw in p.stdout:
            line = console_line(raw)
            if line is not None:
                out.write(line)
                out.flush()
        p.wait()
    finally:
        timer.cancel()
    with open(status_path, 'rb') as f:
        status_text = f.read()
    if expired.is_set():
        print('kernel_vm: the machine ran past --timeout %d s' % timeout_s, file=sys.stderr)
    elif not STATUS.search(status_text):
        print('kernel_vm: the machine stopped without a status (QEMU exit %d)'
              % p.returncode, file=sys.stderr)
    return exit_status(status_text, expired.is_set())


def parse_args(argv):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    which = ap.add_mutually_exclusive_group(required=True)
    which.add_argument('--kernel', help='the vmlinuz to boot (/boot/vmlinuz-<release>)')
    which.add_argument('--ci-kernel', action='store_true',
                       help='the newest installed %s kernel' % CI_SERIES)
    ap.add_argument('--cpus', type=int, default=4)
    ap.add_argument('--mem', type=int, default=4096, help='MiB of guest memory')
    ap.add_argument('--root', action='store_true', help='run CMD as root')
    ap.add_argument('--timeout', type=int, default=1800, help='seconds')
    ap.add_argument('--modules', default='/lib/modules',
                    help='where <release>/modules.dep is')
    rest = []
    if '--' in argv:
        k = argv.index('--')
        argv, rest = argv[:k], argv[k + 1:]
    a = ap.parse_args(argv)
    if not rest:
        ap.error('no command after --')
    a.command = rest
    return a


def main(argv=None):
    a = parse_args(sys.argv[1:] if argv is None else argv)
    sys.path.insert(0, os.path.join(ROOT, 'tools', 'test-runner'))
    import qemu_run
    qemu = qemu_run.qemu_binary('qemu-system-x86_64')
    if not os.access('/dev/kvm', os.R_OK | os.W_OK):
        sys.exit('kernel_vm: /dev/kvm is not usable by this user')
    kernel = a.ci_kernel and ci_kernel() or a.kernel
    release = kernel_version(kernel)
    decompresses = kernel_decompresses(release, os.path.dirname(os.path.realpath(kernel)))
    modules = [module_payload(f, decompresses)
               for f in module_files(os.path.join(a.modules, release))]
    user = None if a.root or os.getuid() == 0 else pwd.getpwuid(os.getuid())
    argv_guest, env = guest_command(a.command, user)
    image_bytes = initramfs(build_init(), modules, spec(os.getcwd(), env, argv_guest))
    with tempfile.TemporaryDirectory(prefix='kernel_vm-') as d:
        image, status = os.path.join(d, 'initrd.gz'), os.path.join(d, 'status')
        with open(image, 'wb') as f:
            f.write(image_bytes)
        open(status, 'wb').close()
        return boot(qemu_command(qemu, kernel, image, status, a.cpus, a.mem), status,
                    a.timeout)


if __name__ == '__main__':
    sys.exit(main())
