# Setting up the counters

For `profile-uprof`, when `doctor` does not say that the runner is `installed` and every set
`ready`. On the PC both are done (2026-12-24). Each step below needs the owner at the PC, for
one administrator prompt: ask first, say what it changes, and dry-run a changed script
unelevated before that.

| `doctor` says | Do |
|---|---|
| `not installed` | "The runner" |
| `installed, but not the runner.ps1 of this checkout` | nothing if the runs work; to use this checkout's, `-Remove`, then "The runner" |
| `not in the registry: ...` | "The events": `-Remove`, then enter them |
| `--uprof` or its path is wrong | the owner installs uProf, or `VTR_UPROF` names it |

Copy the scripts to a folder on a Windows drive (`%LOCALAPPDATA%\vtr-counters-install`),
since an elevated Windows program does not read WSL's files. Remove the folder afterwards.

## The runner

`tools/perf/counters/runner.ps1` runs elevated, as the scheduled task
`\vtr\counters-runner`. It starts no program: it records every thread switch of the machine
with the counters, for at most 600 s, while `uprof.py` runs the workload unelevated. The
trace stays in a folder that only administrators can read and is deleted; the counts of the
one program named come out. So any program of that user can learn the counts of any
program's threads, by its file name. That is all that installing it gives away.

Read `runner.ps1` and `install.ps1`, and take the `sha256sum` of the runner. Then, elevated:

```powershell
powershell -ExecutionPolicy Bypass -File install.ps1 -User DOMAIN\name `
  -Inbox C:\Users\name\AppData\Local\vtr-counters\inbox -Sha256 HASH
```

The same with `-Remove` takes the task and `C:\Program Files\vtr-counters` away.

## The events

`tools/perf/counters/zen3.wprp` defines them, for family 0x19, model 0x21, stepping 0 only.
`register.ps1`, beside it, has Windows' `wpr.exe` enter them below
`HKLM\SYSTEM\CurrentControlSet\Control\WMI\ProfileSource`, where they stay over a restart.
It then compares what Windows kept with the file. Its exit status is the number of events
that are wrong, and `register.txt` beside it names them.

```powershell
powershell -ExecutionPolicy Bypass -File register.ps1 -Remove   # elevated; before a change
powershell -ExecutionPolicy Bypass -File register.ps1           # elevated
powershell -ExecutionPolicy Bypass -File register.ps1 -Check    # not elevated
```

A new event: add it to `zen3.wprp` with a code up to 0xFF, a name that begins `AMD_`, and a
row in [counters.md](counters.md). Compare its count with the same code in WSL2 before
trusting it.
