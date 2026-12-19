"""Installer boundary fixtures; real downloads/imports are separate owned evidence."""
import hashlib
import io
import os
from pathlib import Path
import shutil
import re
import subprocess
import tarfile
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class OrdinaryPeers(unittest.TestCase):
    def test_real_isolated_import_rejects_missing_wrong_and_broken_package(self):
        script = (ROOT / 'tools/interop/fetch-ordinary.sh').read_text()
        probe = re.search(r'"\$py" -I -c \'(.*?)\'', script, re.S)[1]
        for content in (None, '__version__ = "wrong"\n',
                        'raise ImportError("fixture unavailable")\n',
                        '__version__ = "1.9.3"\n'):
            with self.subTest(content=content), tempfile.TemporaryDirectory() as tmp:
                env = Path(tmp) / 'env'
                host = Path(tmp) / 'host/aioquic'
                host.mkdir(parents=True)
                (host / '__init__.py').write_text('__version__ = "1.9.3"\n')
                subprocess.run(['/usr/bin/python3', '-I', '-m', 'venv', '--without-pip',
                                str(env)], check=True, capture_output=True)
                if content is not None:
                    package = next((env / 'lib').glob('python*/site-packages')) / 'aioquic'
                    package.mkdir()
                    (package / '__init__.py').write_text(content)
                result = subprocess.run([str(env / 'bin/python'), '-I', '-c', probe],
                                        capture_output=True, text=True,
                                        env={**os.environ, 'PYTHONPATH': str(host.parent)})
                self.assertEqual(result.returncode == 0, content == '__version__ = "1.9.3"\n')
                if result.returncode == 0:
                    self.assertIn(str(env), result.stdout)

    def test_artifact_and_environment_failures(self):
        for failure in ('', 'curl', 'download', 'archive', 'binary', 'missing',
                        'install', 'import'):
            with self.subTest(failure=failure), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                (root / 'tools/interop').mkdir(parents=True)
                binary = b'fixture h2spec\n'
                archive = root / 'archive'
                with tarfile.open(archive, 'w:gz') as tar:
                    if failure != 'missing':
                        info = tarfile.TarInfo('h2spec')
                        info.size = len(binary)
                        tar.addfile(info, io.BytesIO(binary))
                script = (ROOT / 'tools/interop/fetch-ordinary.sh').read_text()
                script = script.replace(
                    '157ee0de702e01ad40e752dbf074b366027e550c8e7504f9450da2809e279318',
                    '0' * 64 if failure == 'archive' else
                    hashlib.sha256(archive.read_bytes()).hexdigest())
                script = script.replace(
                    'ac679b916bcd46c52314b17c8903d8dffebf0f2357586d272731f6d8bfd5e9f7',
                    '0' * 64 if failure == 'binary' else hashlib.sha256(binary).hexdigest())
                (root / 'tools/interop/fetch-ordinary.sh').write_text(script)
                shutil.copy(ROOT / 'tools/interop/aioquic-requirements.txt',
                            root / 'tools/interop')
                scripts = {
                    'curl': 'if [ "$1" = --version ]; then echo "Features: '
                            + ('HTTPS' if failure == 'curl' else 'HTTPS HTTP2')
                            + '"; exit; fi\ntouch "$HOME/download-attempted"\n'
                            + ('exit 71\n' if failure == 'download' else
                               'cp "$HOME/archive" "$5"\n'),
                    'python3': 'case "$*" in\n*-m\\ venv*)\n'
                               'mkdir -p "$4/bin"\ncp "$HOME/venv-python" "$4/bin/python"\n'
                               ';;\nesac\n',
                    'venv-python': 'echo "$*" >> "$HOME/python-log"\n'
                                   'case "$*" in\n*install*) '
                                   + ('exit 72' if failure == 'install' else ':') + ';;\n'
                                   '*-c*) ' + ('exit 73' if failure == 'import' else ':')
                                   + ';;\nesac\n',
                }
                for name, body in scripts.items():
                    path = root / name
                    path.write_text('#!/bin/sh\nset -eu\n' + body)
                    path.chmod(0o755)
                result = subprocess.run(['sh', 'tools/interop/fetch-ordinary.sh'], cwd=root,
                                        env={**os.environ, 'HOME': tmp,
                                             'PATH': tmp + ':/usr/bin:/bin'},
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode == 0, not failure, result.stderr)
                self.assertIn('selected curl ' + str(root / 'curl'), result.stdout)
                self.assertEqual((root / 'download-attempted').exists(), failure != 'curl')
                if not failure:
                    log = (root / 'python-log').read_text()
                    for option in ('--isolated', '--require-hashes', '--only-binary=:all:',
                                   '--no-cache-dir', 'pip check', 'aioquic.__file__'):
                        self.assertIn(option, log)
                    self.assertEqual((root / '.local/opt/h2spec-2.6.0/h2spec').read_bytes(),
                                     binary)


if __name__ == '__main__':
    unittest.main()
