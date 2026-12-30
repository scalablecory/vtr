#!/usr/bin/env python3
"""What the databases' machine does by itself: it runs in there as root, from its start on.

It makes the key by which ssh knows this start, prepares the blank disk for the databases, lets in
its own subnet alone, says on the console how it is reached, and turns the machine off once nobody
has controlled it for PATIENCE seconds. Whoever controls it is a connection to ssh; PostgreSQL and
memcached are started over that (../database.py). Each line that it says begins with "databases: ".
"""
import ipaddress
import json
import os
import platform
import subprocess
import sys
import time

PATIENCE = 600  # seconds without a connection to ssh
LOOK = 5
ADDRESS = 60  # seconds to get one
HOST_KEY = '/etc/ssh/host_key'
DATA = '/srv'
SSH = 22
# Where database.py finds free ports (free_port).
PORTS = '20000-32767'
# Before there is an address nobody gets in; the answers of DHCP come from port 67.
RULES = """flush ruleset
table inet machine {
  chain input {
    type filter hook input priority 0; policy drop;
    iif lo accept
    ct state established,related accept
    udp sport 67 udp dport 68 accept
    %s
  }
}
"""
OWN_SUBNET = 'ip saddr %%s tcp dport { %d, %s } accept' % (SSH, PORTS)


def say(text):
    print('databases: ' + text, flush=True)


def run(*command, **options):
    return subprocess.run(command, check=True, text=True, stdout=subprocess.PIPE, **options).stdout


def blank_disk(disks):
    """The one of lsblk's that has nothing on it, never one with anything that lsblk knows. None
    when there is none, or more than one."""
    blank = [disk['path'] for disk in disks
             if disk['type'] == 'disk' and not disk.get('children') and not disk['fstype']
             and not disk['pttype'] and not disk['ro']]
    return blank[0] if len(blank) == 1 else None


def make_room():
    """Where the databases' files go: the blank disk, or memory where a trial has none."""
    disks = json.loads(run('lsblk', '--json', '--output', 'PATH,TYPE,FSTYPE,PTTYPE,RO',
                           '--tree'))['blockdevices']
    disk = blank_disk(disks)
    if disk:
        run('mkfs.ext4', '-q', '-E', 'lazy_itable_init=0,lazy_journal_init=0', disk)
        run('mount', '-o', 'noatime', disk, DATA)
    else:
        run('mount', '-t', 'tmpfs', '-o', 'size=75%', 'data', DATA)
    run('chown', 'bench:bench', DATA)
    return disk or 'memory'


def let_in(rule):
    run('nft', '-f', '-', input=RULES % rule)


def own_address(links):
    """The first address of ip's list beside those of this machine alone, with its subnet."""
    for link in links:
        for one in link.get('addr_info', ()):
            if one['family'] == 'inet' and one['scope'] == 'global':
                return ipaddress.ip_interface('%s/%d' % (one['local'], one['prefixlen']))
    return None


def wait_for_address():
    end = time.monotonic() + ADDRESS
    while time.monotonic() < end:
        found = own_address(json.loads(run('ip', '-json', '-4', 'address')))
        if found:
            return found
        time.sleep(0.1)
    return None


def is_controlled():
    return bool(run('ss', '-Hnt', 'state', 'established', 'sport = :%d' % SSH).strip())


def watch(controlled=is_controlled, clock=time.monotonic, pause=time.sleep):
    """Returns once nobody has controlled it for so long."""
    last = clock()
    while clock() - last < PATIENCE:
        pause(LOOK)
        if controlled():
            last = clock()


def main():
    let_in('')
    run('ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-C', 'databases', '-f', HOST_KEY)
    data = make_room()
    address = wait_for_address()
    if address is None:
        say('no address in %d s' % ADDRESS)
        return 1
    let_in(OWN_SUBNET % address.network)
    run('systemctl', 'start', 'way-in.service')
    say('kernel %s, %d cores, %d MiB, data on %s' % (
        platform.release(), os.cpu_count(),
        os.sysconf('SC_PAGE_SIZE') * os.sysconf('SC_PHYS_PAGES') >> 20, data))
    with open(HOST_KEY + '.pub', encoding='ascii') as f:
        say('key ' + ' '.join(f.read().split()[:2]))
    # Last: who has read this line can come.
    say('address %s' % address.ip)
    watch()
    say('ended: nobody controlled this machine for %d s' % PATIENCE)
    return 0


if __name__ == '__main__':
    sys.exit(main())
