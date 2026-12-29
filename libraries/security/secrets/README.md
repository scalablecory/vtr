# secrets

Status: experimental (0.1.0). Hosted only: it is about files and terminals. Decision 0279.

Names: target `vtr::secrets`, include `<vtr/secrets/...>`, namespace `vtr::secrets`.

A key or a password that a program keeps for itself, in a file that is its user's alone,
and a passphrase that a person types without showing it. This library has the calls, their
promises and the steps; [`secrets-linux`](../../../hal/linux/secrets-linux/README.md) and
[`secrets-windows`](../../../hal/windows/secrets-windows/README.md) bring them to a
system. A program names `secrets-system` in CMake and includes `<vtr/secrets/system.hpp>`.
[USAGE.md](USAGE.md) shows it in use. It encrypts nothing: for that,
[`crypto`](../crypto/README.md) has `box` and `passphrase_box`.

- Made once and read back after that, in one call, for a private key or any bytes.
- A file is whole under its name or not there, and for its user alone from the start.
- A file that is there is never written over, but by `replace`.
- A secret that others can read or change is refused, and the text says what to do.
- A passphrase from a terminal, or from the standard input of a script.
- Memory that is erased when it goes.

API: `vtr/secrets/calls.hpp` (`path_for`, `read_or_make`, `read_or_make_key`, `read_key`,
`read`, `make`, `replace`, `lock`, `ask_passphrase`, `ask_new_passphrase`),
`vtr/secrets/bytes.hpp` (`bytes`), `vtr/secrets/error.hpp` (`error`).

Untrusted input: a file that somebody else may have put in the secret's place, and what is typed or pasted at a terminal or comes from a script, fuzzed by `secrets_fuzz` (read whole or refused, never written over; a line is text or refused)
Footprint gate: `secrets_footprint`

## Files

- `include/vtr/secrets/calls.hpp`: what a program calls, and what is promised of it.
- `include/vtr/secrets/bytes.hpp`: `bytes`, memory for a secret.
- `include/vtr/secrets/error.hpp`: why something was not read, kept or asked for.
- `include/vtr/secrets/file_calls.hpp`: for a new system: the steps, over what it has for
  files (`file_calls`), and the table of what may be there.
- `include/vtr/secrets/console_calls.hpp`: the same for a terminal (`console_calls`).

## Ownership, cancellation, allocation

`bytes` owns its memory, which comes from the general heap, and erases it before it goes
back. Nothing else is kept between calls, but for a `file_lock`, which holds until it
goes. All calls block, a passphrase for as long as the person takes; nothing cancels them.
They may run in several threads at once: a second question waits for the first answer.

### Errors

What fails throws a kind of `vtr/core/failure.hpp` with one of `secrets::error`; the list
in `error.hpp` has the kind beside each. No file, for `read`, and a lock that another
program has, for `lock`, are values: nothing. Memory that is not there is
`std::bad_alloc`.

After a throw no file was made and the old one is as it was, with one exception:
`perhaps_lost` says that the file is there, but that the system could not promise that a
power cut leaves it there. What `draw` throws passes through `read_or_make`, with nothing
made; what `when_made` throws does too, and the file stays. The terminal shows again,
whatever was thrown.

The one conversion boundary is `ask_passphrase`: it catches a refused line to throw away
the rest of what was pasted, and throws the same again.

## Limits and frames

- `read_or_make`, `read_key` and `read` take files of up to 1 MiB (`most_secret`); `read`
  takes another limit.
- A passphrase has up to 1024 bytes (`most_passphrase`). A longer one is refused, not cut.
- `ask_new_passphrase` tries three times.
- A lock is one for all files of a folder.
- What an ended program left beside a file is removed by a call that comes a minute later.
- No coroutines, no frames.

## Known hazards

- **A path without a folder is another secret in each folder.** `"garage.code"` alone is
  looked for where the program is started, and a new one is made there. `path_for` gives
  one place, and `when_made` says that a secret is new.
- **Only the file's own folder is looked at.** Whoever may write in a folder above it can
  put another folder, with an old secret or theirs, in its place.
- **In a folder like /tmp a stranger can come first.** Before the first start they can put
  a link there, to a file of this user's whose content they know. Keep no secret there.
- **A restored backup may stop the program.** Many tools give a file ordinary rights, and
  then it is refused until somebody closes it (`error::others_can_use`).
- **A program that is killed while it asks leaves a terminal that shows nothing.** `reset`
  or `stty echo` brings it back. Ctrl-C is no such case.
- **A pasted line that comes late is not seen.** Of several lines the rest is waited for
  0.05 s after the first. What comes later goes to whoever reads next, such as the shell.
- **Nobody may learn that a secret is new.** `when_made` is not called after
  `perhaps_lost`, nor when the program is ended just before it. The next start finds the
  file and says nothing.
- **Swap and crash files are not covered.** The system may write a program's memory to the
  disk when memory is short, or all of it when the program crashes.
- **An ended program can leave a second file with the secret.** It is
  `NAME.0123456789abcdef.new`, for its user alone, and stays until a program that makes,
  replaces or reads NAME (`read_or_make`) comes by a minute later. If none does, remove
  it.

## Not supported

The stores that systems have for passwords (Windows' Credential Manager and DPAPI, the
Secret Service of a Linux desktop, a TPM). Memory that is kept out of the swap file.
macOS. The passwords of a server's users: [`passwords`](../passwords/README.md). A secret
in several files that change together: keep both in one file, as
[`x509`](../x509/USAGE.md)'s device does.

## Verification

- `secrets_test` (19 cases): the steps over a disk in memory whose every call can fail and
  whose power can go at each step; two programs at once; each state of the table in
  `file_calls.hpp`; each error's kind and text.
- `secrets_erase_test` (4 cases): no memory goes back to the heap with the secret in it.
- `secrets_console_test` (5 cases): the keys of a person and the lines of a script.
- `secrets_fuzz`: a stranger's file and what is typed.
- The systems' own tests are in `secrets-linux` and `secrets-windows`: users, rights, full
  disks, programs at once, a terminal.
- `secrets_key_runs`, `secrets_first_runs`, `secrets_token_runs`: the guide's programs,
  started as a person does, the first from two folders and again after the `chmod 600`
  that its refusal names, and on Linux watched at each call of the system for the rights
  of the file. The `icacls` lines are typed by `secrets_windows_test`.
- `tests/mutations.json` has the faults that these tests are known to find.

## Benchmarks

`secrets_bench` is what a start pays. On Linux a key is read in 21 us, of which 13 us are
the look at the folder and its flush; a key is replaced in 2.4 ms, nearly all of it the
disk's. 2026-12-28, AMD Ryzen 9 5950X, clang 20.1.2 optimized (linux-clang), a virtual
disk under WSL2, median of 5 runs beside other work (1-minute load average 7.7), not under
the measurement lock: an order of size, not a promise.
