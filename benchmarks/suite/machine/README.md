# A machine for the databases

PostgreSQL and memcached in a virtual machine of their own, for the servers that run on
Windows or are a machine of Hyper-V. A server calls the machine's own address, and no
program of the suite stands in between. The versions, settings and data are those of the
databases in WSL: `../database.py` itself runs in the machine.

## Use it

```sh
benchmarks/suite/suite_check.py FOLDER --windows --databases vtr-databases
benchmarks/suite/suite.py FOLDER --windows --databases vtr-databases
benchmarks/suite/conformance.py --databases vtr-databases SERVER.exe
```

Servers on Windows and on Hyper-V are refused without `--databases`, since they do not
reach databases in WSL.

Each of them starts the machine, and turns it off when it ends. On Hyper-V that needs the
runners of `tools/hyperv/README.md`, once installed. `--databases vtr-test` takes the
machine that is there for images, for an hour at most. `--databases qemu` is a trial for
servers in WSL, with QEMU's own network: no measurement, since QEMU then passes on what
goes between a server and the databases.

The whole machine has 2 processors and 2 GB: room for two sets of the databases, of which
a measurement uses one. `vtr-test` has no disk for their files, which are in its memory.
So it has 4 GB and room for one set, and `suite_check.py` tries one server after the
other there. PostgreSQL's log takes at most a third of what the files have
(`max_wal_size`), and never more than the 4 GB that it gets in WSL. When a disk or the
memory is full all the same, that is the first thing that a cell says.

It has been tried in QEMU, and on Hyper-V as `vtr-test` with servers on Windows;
`vtr-databases` has not run yet.

Nothing stays for the next run: the machine's disks are new each time. Within one run each
start of a server gets a new copy of the data. In QEMU, with the files in memory as in
`vtr-test`, 20 minutes of `suite_long.py` left 0.5 of 2.9 GB of their room free, and
another start in the same machine ran after it.

A machine on Hyper-V is one program's at a time. Another that wants it says since when it
is in use, and gives up after two minutes.

`conformance.py` holds answers back and reads what a server sends. It has the machine's
own kernel do that (`wire.py`), so the server's connections go straight to the databases
there too. `suite.py` and `suite_check.py` look before each start that nothing of it is
left, and refuse the start otherwise.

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

A git worktree without a disk in its own `build/databases-machine` takes the one in the
main checkout. So run the command there once, and every worktree has it.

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
| `place.py` | `--databases`: starts the machine for a run, and tells its programs where it is |
| `wire.py` | what `conformance.py` does to the machine's network, and the look that nothing of it is left |
| `there.py` | `database.py`'s class for databases that run there |
| `serve.py` | runs in the machine and takes the calls of `there.py` |
| `in_hyperv.py` | the machine on Hyper-V: `tools/hyperv/hv_run.py` starts it, and ssh reaches it through `tools/hyperv/relay.cpp` |
| `in_qemu.py` | the machine in QEMU, for trials |

## Verification

`databases_machine_test` (10 cases), `databases_there_test` (19 cases) and
`databases_place_test` (29 cases) run no machine: which disk is formatted, when the
machine ends, how its console is read, that a broken ssh is made again with its sockets,
that a killed program's ssh ends, that a lost control is said before anybody waits for the
machine, which calls are taken, which reason is told first, how a capture is read, that a
start with a delay or a capture is refused, what is said when another program has the
machine, and that a start given up leaves nothing that waits. `tests/mutations.json` has
the faults they were seen to find.
