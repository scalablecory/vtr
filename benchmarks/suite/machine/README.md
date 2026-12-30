# A machine for the databases

PostgreSQL and memcached in a virtual machine of their own, for the servers that run on
Windows or are a machine of Hyper-V. A server calls the machine's own address, and no
program of the suite stands in between. The versions, settings and data are those of the
databases in WSL: `../database.py` itself runs in the machine.

It has been tried in QEMU and on Hyper-V. The suite does not use it yet.

## Make the disk

```sh
python3 -u benchmarks/suite/machine/make_disk.py --folder build/databases-machine
```

It takes two minutes, writes only into that folder, and needs QEMU with KVM, OVMF,
`mtools` and `ssh-keygen`. Ubuntu's small cloud image, checked against the sha256 in the
script, runs in QEMU and puts the system together from Ubuntu's packages of one named day,
whose signatures apt checks. The result is `databases.vhdx` (1 GiB, half of it free), and
`key`, the only way into the machine. Whoever has the file `key` controls a machine that
is started from this disk; it opens nothing else.

## What the machine does

- It lets in its own subnet alone: ssh, and the ports 20000 to 32767 of the databases.
  Nobody has a password.
- Its key for ssh is new at each start. It says that key and its address on the serial
  console.
- The databases' files go to the one empty disk that it finds. Without one they go to
  memory.
- No timer or update works beside the databases.
- It turns itself off when nobody has been connected over ssh for ten minutes.

## Files

| File | Holds |
|---|---|
| `make_disk.py`, `in_builder.sh` | the disk: what runs here, and what runs in the machine that builds it |
| `machine.py` | what the machine does from its start to its end |
| `machine.service`, `way-in.service`, `machine.network`, `sshd.conf` | its settings |
| `control.py` | the way into it: commands, files and sockets over ssh |
| `there.py` | `database.py`'s class for databases that run there |
| `serve.py` | runs in the machine and takes the calls of `there.py` |
| `in_hyperv.py` | the machine on Hyper-V: `tools/hyperv/hv_run.py` starts it, and ssh reaches it through `tools/hyperv/relay.cpp` |
| `in_qemu.py` | the machine in QEMU, for trials |

## Verification

`databases_machine_test` (10 cases) and `databases_there_test` (12 cases) run no machine:
which disk is formatted, when the machine ends, how its console is read, that a broken ssh
is made again with its sockets, that a lost control is said before anybody waits for the
machine, and which calls are taken. `tests/mutations.json` has the faults they were seen
to find.
