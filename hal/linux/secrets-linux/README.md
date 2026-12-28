# secrets-linux

Status: experimental (0.1.0). Linux only. Decision 0279.

Names: target `vtr::secrets-linux`, include `<vtr/secrets/system.hpp>`, namespace
`vtr::secrets`: a system for `secrets`.

[`secrets`](../../../libraries/security/secrets/README.md) on Linux: a key or a password
in a file that only its user can read, and a passphrase typed at the terminal. What the
calls promise is there, and its [guide](../../../libraries/security/secrets/USAGE.md)
shows them in use. A program names `secrets-system` in CMake, and is then the same on
Windows.

- A file is made with mode 0600 under a drawn name, and gets its own with `renameat2`,
  which never takes the place of another; `link` where a disk or a kernel does not know
  that.
- The file and then its folder go to the disk (`fsync`) before a call returns.
- Others are the group and everybody, by the file's mode, and any user but root who owns
  it. A folder is open to others when everybody or its group may write in it without the
  sticky bit, or when it is another user's. A group that has the user's name and nobody
  else in it is no other, nor is any group with `secrets::with_group`, unless the file has
  an access list.
- A link is followed, and the folder of each one on the way is looked at. The
  administrator (`sudo`) does not follow one that another user may have made: they would
  choose which file is read or written. In a folder like /tmp that goes by whose the link
  is, elsewhere by whose the folder is.
- `path_for` is `$XDG_DATA_HOME`, or `~/.local/share`.
- A person types at the standard input when that is a terminal, whose settings are put
  back after each answer. The question goes to the standard error.

API: `vtr/secrets/system.hpp`, which is `vtr/secrets/calls.hpp` with its functions here.

Untrusted input: a file that somebody else may have put in the secret's place, and what is typed, fuzzed by `secrets_fuzz` (the steps of `secrets`, over files and keys in memory)
Footprint gate: `secrets_footprint`

## Files

- `include/vtr/secrets/system.hpp`: the name that is the same on every system.
- `src/files.cpp`: the calls for files.
- `src/place.cpp`: `path_for`.
- `src/console.cpp`: the calls for the terminal.

## Ownership, cancellation, allocation

As `secrets` says. Descriptors are closed when a call returns, but for a `file_lock`'s,
and none is inherited by a program that this one starts.

### Errors

`secrets` has the list. `cannot_write` is also what a folder that is not there gives, and
`disk_full` also a quota or a limit for one file.

## Limits and frames

A lock is `flock` on the folder itself, so it leaves no file. No coroutines, no frames.

## Known hazards

- **Whoever can open the folder can hold its lock.** `lock` then answers that another
  program has it, for as long as that user likes.
- **A folder that cannot be listed is not flushed.** Where a program may make files and
  not list them, the file's name may be gone after a power cut, and nothing says so.

## Not supported

Access lists are seen only as far as they show in the group's bits, which hold the most
that any of them allows. Capabilities other than root's. Kernels before 3.15 on a disk
that knows no second name for a file.

## Verification

- `secrets_linux_test` (21 cases): modes and owners (another user's file in a namespace of
  its own), folders, links, a full disk, a disk that does not write, a kernel without
  `renameat2`, programs and threads at once, the lock, and a pseudo-terminal with a
  person's keys: nothing shown, Ctrl-C, several lines pasted, a pipe.
- `secrets_linux_calls_test` (13 cases): the administrator and another user's link,
  another user's folder, whose a group is, access lists, a volume's group, a sweep at the
  wrong moment; the calls that reach the system, counted, failing and the last one of a
  program that is killed: the folders' flush before a secret is given out, signals, a
  container that forbids `renameat2`, a disk without locks.
- `tests/mutations.json` has the faults that these tests are known to find.
- **Not tested**: a power cut on a real disk; `secrets_test` has it over a disk in memory.

## Benchmarks

`secrets_linux_bench` is the program of
[`secrets`](../../../libraries/security/secrets/README.md#benchmarks), whose numbers are
from here: 21 us for a key at the start. 2026-12-28, AMD Ryzen 9 5950X, 1-minute load
average 7.7.
