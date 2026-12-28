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

API: `vtr/secrets/calls.hpp` (`read_or_make`, `read_or_make_key`, `read_key`, `read`,
`make`, `replace`, `lock`, `ask_passphrase`, `ask_new_passphrase`),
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

### Errors

What fails throws a kind of `vtr/core/failure.hpp` with one of `secrets::error`; the list
in `error.hpp` has the kind beside each. No file, for `read`, and a lock that another
program has, for `lock`, are values: nothing. Memory that is not there is
`std::bad_alloc`.

After a throw no file was made and the old one is as it was, with one exception:
`perhaps_lost` says that the file is written, but that the system could not promise that a
power cut leaves it there. What `draw` throws passes through `read_or_make`, with nothing
made. The terminal shows again, whatever was thrown.

The one conversion boundary is `ask_passphrase`: it catches a refused line to throw away
the rest of what was pasted, and throws the same again.

## Limits and frames

- `read_or_make`, `read_key` and `read` take files of up to 1 MiB (`most_secret`); `read`
  takes another limit.
- A passphrase has up to 1024 bytes (`most_passphrase`). A longer one is refused, not cut.
- `ask_new_passphrase` tries three times.
- No coroutines, no frames.

## Known hazards

- **Whoever may write in the folder can put an old file back,** or take the file away, and
  then the next start makes a new secret. Rights on the file do not prevent it.
- **A restored backup may stop the program.** Many tools give a file ordinary rights, and
  then it is refused until somebody closes it (`error::others_can_use`).
- **A program that is killed while it asks leaves a terminal that shows nothing.** `reset`
  or `stty echo` brings it back. Ctrl-C is no such case.
- **Swap is not covered.** The system may write a program's memory to the disk.
- **An unfinished file may stay.** A power cut can leave `NAME.0123456789abcdef.new`, with
  the secret or a part of it in it, for its user alone. Nothing reads it, or removes it.

## Not supported

The stores that systems have for passwords (Windows' Credential Manager and DPAPI, the
Secret Service of a Linux desktop, a TPM). Memory that is kept out of the swap file.
macOS. A passphrase that a program checks at a login. A secret in several files that
change together: keep both in one file, as [`x509`](../x509/USAGE.md)'s device does.

## Verification

- `secrets_test` (10 cases): the steps over a disk in memory whose every call can fail and
  whose power can go at each step; two programs at once; each state of the table in
  `file_calls.hpp`; `bytes` erased.
- `secrets_console_test` (5 cases): the keys of a person and the lines of a script.
- `secrets_fuzz`: a stranger's file and what is typed.
- The systems' own tests are in `secrets-linux` and `secrets-windows`: users, rights, full
  disks, programs at once, a terminal.
- `secrets_first_runs`, `secrets_token_runs`: the guide's programs, started as a person
  does, and on Linux watched at each call of the system for the rights of the file.

## Benchmarks

None: a program calls this once, when it starts, and then it waits for the disk.
