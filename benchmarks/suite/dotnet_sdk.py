"""Which .NET SDK builds the servers on ASP.NET Core here: that of Windows where there is one, as on
the PC, whose Linux has none; else the `dotnet` on the PATH. Nothing is installed.
"""
import os
import re
import shutil
import subprocess

NEEDED = 10  # the servers are programs for net10.0, which a newer SDK builds too
WINDOWS = '/mnt/c/Program Files/dotnet/dotnet.exe'


def is_of_windows():
    return shutil.which('cmd.exe') is not None and os.path.exists(WINDOWS)


def versions():
    """What `dotnet --list-sdks` names, or None without a `dotnet`. One that has only the runtime
    names nothing."""
    try:
        said = subprocess.run(['dotnet', '--list-sdks'], capture_output=True, text=True,
                              check=False).stdout
    except OSError:
        return None
    return re.findall(r'^(\d+\.\S+) \[', said, re.M)


def why_not():
    """Why nothing here can build them, or an empty text."""
    if is_of_windows():
        return ''
    there = versions()
    if there is None:
        found = 'there is no `dotnet` on the PATH'
    elif not there:
        found = '`dotnet --list-sdks` names none'
    elif max(int(each.split('.')[0]) for each in there) < NEEDED:
        found = '`dotnet --list-sdks` names only ' + ', '.join(there)
    else:
        return ''
    return "ASP.NET Core's server takes an SDK of .NET %d or newer to build, and %s" % (
        NEEDED, found)
