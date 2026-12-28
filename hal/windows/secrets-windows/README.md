# secrets-windows

Status: experimental (0.1.0). Windows only. Decision 0279.

Names: target `vtr::secrets-windows`, include `<vtr/secrets/system.hpp>`, namespace
`vtr::secrets`: a system for `secrets`.

[`secrets`](../../../libraries/security/secrets/README.md) on Windows: a key or a password
in a file that only its user can read, and a passphrase typed at the console. What the
calls promise is there, and its [guide](../../../libraries/security/secrets/USAGE.md)
shows them in use. A program names `secrets-system` in CMake, and is then the same on
Linux.

- A file is made with an access list of its own: its user, the system and the
  administrators, and nothing that it would have from its folder.
- It gets its name with `MoveFileExW`, written through to the disk, and tried again for
  half a second while a virus scanner or another program has the file open.
- Others are whoever else the access list names, and any other owner. A list with lines of
  an unusual kind gives `known::not_known`.
- A passphrase is UTF-8 whatever the console's code page is.

API: `vtr/secrets/system.hpp`, which is `vtr/secrets/calls.hpp` with its functions here.

Untrusted input: a file that somebody else may have put in the secret's place, and what is typed, fuzzed by `secrets_fuzz` (the steps of `secrets`, over files and keys in memory)
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/secrets/system.hpp`: the name that is the same on every system.
- `src/files.cpp`: the calls for files.
- `src/console.cpp`: the calls for the console.

## Ownership, cancellation, allocation

As `secrets` says. Handles are closed when a call returns, but for a `file_lock`'s, and
none is inherited by a program that this one starts.

### Errors

`secrets` has the list. `cannot_write` is also what a folder that is not there gives.

## Limits and frames

A path that is no UTF-8 is taken as text in the program's code page, as the arguments of
`main` are. A lock is a file `NAME.lock`, which Windows removes when it goes. No
coroutines, no frames.

## Known hazards

- **A program under some terminals sees a pipe.** Git's older one (mintty) gives a program
  no console: what is typed there shows, and is taken as a script's line.
- **A lock that may not be made looks taken.** In a folder where this program may make no
  file, `lock` gives nothing, as if another program had it.

## Not supported

Groups in an access list are not looked into: one that has only this user in it is others.

## Verification

`secrets_windows_test` (10 cases), on Windows (decision 0210 item 5), in the
`windows-clang` preset: the access list that a new file has and what is refused, threads
at once, a file replaced while it is read, the lock, and a console without a window
(`CreatePseudoConsole`) with a person's keys: nothing shown, Ctrl-C, several lines pasted.

- **Not tested**: a disk that knows no rights, and another user's file; both are in
  `secrets_test`, over a disk in memory.

## Benchmarks

None: a program calls this once, when it starts, and then it waits for the disk.
