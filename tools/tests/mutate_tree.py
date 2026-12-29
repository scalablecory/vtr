"""A repository with nothing but mutate.py in it, for the tests that run the tool: it reads
every file of its repository for the digest of a verdict, documents of the checkout too."""
from pathlib import Path
import shutil
import subprocess

TOOLS = Path(__file__).resolve().parents[1]


def git(root, *args):
    return subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                          cwd=root, capture_output=True, text=True, check=True).stdout.strip()


def make(root):
    """Makes `root` a repository with a copy of the tool as its one commit; its mutate.py."""
    git(root, 'init', '-q')
    Path(root, 'tools', 'size').mkdir(parents=True)
    for f in ('mutate.py', 'cmake_tests.py', 'cmake_kept.py', 'merge_base.py', 'once.py',
              'size/size_check.py'):
        Path(root, 'tools', f).write_text((TOOLS / f).read_text())
    shutil.copytree(TOOLS / 'mutate', Path(root, 'tools', 'mutate'),
                    ignore=shutil.ignore_patterns('__pycache__'))
    git(root, 'add', 'tools')
    git(root, 'commit', '-q', '-m', 'the tool')
    return Path(root, 'tools', 'mutate.py')
