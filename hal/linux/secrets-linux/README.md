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
  it.
- A person types at the standard input when that is a terminal, whose settings are put
  back after each answer. The question goes to the standard error.

API: `vtr/secrets/system.hpp`, which is `vtr/secrets/calls.hpp` with its functions here.

Untrusted input: a file that somebody else may have put in the secret's place, and what is typed, fuzzed by `secrets_fuzz` (the steps of `secrets`, over files and keys in memory)
Footprint gate: `secrets_footprint`

## Files

- `include/vtr/secrets/system.hpp`: the name that is the same on every system.
- `src/files.cpp`: the calls for files.
- `src/console.cpp`: the calls for the terminal.

## Ownership, cancellation, allocation

As `secrets` says. Descriptors are closed when a call returns, but for a `file_lock`'s,
and none is inherited by a program that this one starts.

### Errors

`secrets` has the list. `cannot_write` is also what a folder that is not there gives, and
`disk_full` also a quota or a limit for one file.

## Limits and frames

A lock (`flock`) is one for all files of a folder. No coroutines, no frames.

## Known hazards

- **A lock is not seen on every network drive.** Where `flock` does not work, `lock` holds
  nothing and says nothing.
- **A folder that cannot be listed is not flushed.** Where a program may make files and
  not list them, the file's name may be gone after a power cut, and nothing says so.

## Not supported

Access lists are seen only as far as they show in the group's bits, which hold the most
that any of them allows. Capabilities other than root's. Kernels before 3.15 on a disk
that knows no second name for a file.

## Verification

`secrets_linux_test` (15 cases): modes and owners (another user's file in a namespace of
its own), a full disk, a disk that does not write, a kernel without `renameat2`, programs
and threads at once, the lock, and a pseudo-terminal with a person's keys: nothing shown,
Ctrl-C, several lines pasted, a pipe.

- **Not tested**: a power cut on a real disk; `secrets_test` has it over a disk in memory.

## Benchmarks

None: a program calls this once, when it starts, and then it waits for the disk.
