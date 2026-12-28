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
  an unusual kind gives `known::not_known`. A folder is open to others when they may
  delete what is in it or change its list, or own it.
- A symbolic link is followed, and the folder of each one on the way is looked at. One
  that Windows cannot follow, such as `ln -s` makes under WSL, is refused, and never taken
  for no file.
- `path_for` is `%LOCALAPPDATA%`.
- A passphrase is UTF-8 whatever the console's code page is.

API: `vtr/secrets/system.hpp`, which is `vtr/secrets/calls.hpp` with its functions here.

Untrusted input: a file that somebody else may have put in the secret's place, and what is typed, fuzzed by `secrets_fuzz` (the steps of `secrets`, over files and keys in memory)
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/secrets/system.hpp`: the name that is the same on every system.
- `src/files.cpp`: the calls for files.
- `src/link_target.hpp`: where a symbolic link leads, from what Windows keeps of it.
- `src/place.cpp`: `path_for`.
- `src/console.cpp`: the calls for the console.

## Ownership, cancellation, allocation

As `secrets` says. Handles are closed when a call returns, but for a `file_lock`'s, and
none is inherited by a program that this one starts.

### Errors

`secrets` has the list. `cannot_write` is also what a folder that is not there gives.

## Limits and frames

A path that is no UTF-8 is taken as text in the program's code page, as the arguments of
`main` are. A path has up to 259 letters, and a name 255. A lock is one on the file
`.vtr-secrets-lock` in the folder, hidden and empty, which stays there. No coroutines, no
frames.

## Known hazards

- **A program under some terminals sees a pipe.** Git's older one (mintty) gives a program
  no console: what is typed there shows, and is taken as a script's line.
- **A secret that another program made just now may not be on the disk.** The program that
  makes it waits for the disk (`MOVEFILE_WRITE_THROUGH`). One that finds it in the same
  moment has the file flushed (`FlushFileBuffers`), for which Microsoft promises the
  content and says nothing of the name. A power cut right then may take the name away.

## Not supported

Groups in an access list are not looked into: one that has only this user in it is others.

## Verification

`secrets_windows_test` (24 cases), on Windows (decision 0210 item 5), in the
`windows-clang` preset: the access list that a new file has and what is refused, the
`icacls` lines that the refusal tells, typed as a person does, folders,
links (where this user may make one), a link as WSL makes it, long names, what an ended
program left, threads at once, a file replaced while it is read, the lock, and a console
without a window (`CreatePseudoConsole`) with a person's keys: nothing shown, Ctrl-C,
several lines pasted. `tests/mutations.json` has the faults that it is known to find.

- **Not tested**: a disk that knows no rights, and another user's file; both are in
  `secrets_test`, over a disk in memory. The case that makes symbolic links has not run
  yet: it needs the administrator or Windows' developer mode, and is skipped without. What
  runs is the reading of one that every Windows has, and of made-up ones.

## Benchmarks

`secrets_windows_bench` is the program of
[`secrets`](../../../libraries/security/secrets/README.md#benchmarks): a key is read in
0.54 ms at the start, of which the flush is about 0.2 ms, and replaced in 8.2 ms.
2026-12-28, AMD Ryzen 9 5950X, Windows 11, NTFS, clang 20.1.2 optimized (windows-clang),
median of 5 runs beside other work (1-minute load average 5.7), not under the measurement
lock.
