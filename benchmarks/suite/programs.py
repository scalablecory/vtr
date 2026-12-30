"""Which program of a server answers a row of the suite, and how it is started for it.

The shop's rows are answered by the shops. TechEmpower's seven tests (techempower.md) are answered
by the programs that follow the entries of the projects themselves, and by vtr's shop, which has
the seven calls too. For these all three have PostgreSQL with TechEmpower's settings.
"""
import dataclasses
import functools
import os
import sys

import built
import database

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
VTR = 'build/linux-clang/vtr/shop/shop'  # vtr's optimized build
# As the load tool names them (load/scenario.cpp).
TECHEMPOWER = ('plaintext', 'json', 'db', 'queries', 'updates', 'cached-queries', 'fortunes')


@dataclasses.dataclass(frozen=True)
class Program:
    """`name` is its own in judged.json, `sources` the folder of its sources for built.sources(),
    `program` a path from the repository's root, and `target` the command that builds it."""
    name: str
    sources: str
    program: str
    target: str
    # Until a search has found better ones. A program that has none here chooses by itself: Tokio's
    # as its entry does, and ASP.NET Core's for trials alone (techempower.md, "Its PostgreSQL").
    arguments: list = dataclasses.field(default_factory=lambda: ['--connections', '20'])
    postgres: dict = dataclasses.field(default_factory=dict)  # `more` of database.Databases

    @property
    def environment(self):
        """Known once it is built (built.py)."""
        return built.environment(os.path.join(ROOT, self.program))


def of_shop(server):
    return {
        'vtr': Program('vtr', 'vtr', VTR, 'tools/check.py build -p linux-clang shop'),
        'tokio': Program('tokio', 'tokio', 'build/suite/tokio/release/shop',
                         'benchmarks/suite/servers/build.py tokio'),
        'aspnet': Program('aspnet', 'aspnet',
                          'build/suite/aspnet/publish/shop/release_linux-x64/shop',
                          'benchmarks/suite/servers/build.py aspnet'),
    }[server]


def of_techempower(server):
    if server == 'vtr':  # for this processor, as the other two are
        shop = of_shop(server)
        program, target = (text.replace('linux-clang', 'linux-clang-native')
                           for text in (shop.program, shop.target))
        return dataclasses.replace(shop, program=program, target=target,
                                   postgres=database.TECHEMPOWER)
    return Program(*{
        'tokio': ('tokio-techempower', 'tokio', 'build/suite/tokio/release/techempower',
                  'benchmarks/suite/servers/build.py tokio-techempower'),
        'aspnet': ('aspnet-techempower', 'aspnet-techempower',
                   'build/suite/aspnet-techempower/publish/techempower/release_linux-x64/'
                   'techempower', 'benchmarks/suite/servers/build.py aspnet-techempower'),
    }[server], arguments=[], postgres=database.TECHEMPOWER)


@functools.cache
def folder_on_windows():
    """Where servers/build.py puts this checkout's programs there."""
    sys.path.insert(0, built.SERVERS)
    import build  # noqa: PLC0415 - Windows alone needs it
    return build.windows_out()


def on_windows(row):
    """The same as a program of Windows; `program` is the whole path but for vtr's."""
    if row.name == 'vtr':
        program, target = (text.replace('linux-clang', 'windows-clang')
                           for text in (row.program + '.exe', row.target))
        return dataclasses.replace(row, program=program, target=target)
    place = row.program.removeprefix('build/suite/').replace('linux-x64', 'win-x64') + '.exe'
    return dataclasses.replace(row, program=os.path.join(folder_on_windows(), place),
                               target=row.target + '-windows')


def of_row(server, scenario, windows=False):
    """`server` is 'vtr', 'tokio' or 'aspnet', and `scenario` a name of the load tool."""
    row = of_techempower(server) if scenario in TECHEMPOWER else of_shop(server)
    return on_windows(row) if windows else row
