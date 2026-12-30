# Setting up the counters

For `profile-uprof`, when `doctor` does not say that the runner is `installed` and every set
`ready`. On the PC both are done (2026-12-24). Each step below needs the owner at the PC, for
one administrator prompt: ask first, say what it changes, and dry-run a changed script
unelevated before that.

| `doctor` says | Do |
|---|---|
| `not installed` | "The runner" |
| `installed, but not the runner.ps1 of this checkout` | nothing if the runs work; to use this checkout's, "The runner" |
| `not in the registry: ...` | "The events": `-Remove`, then enter them |
| `--uprof` or its path is wrong | the owner installs uProf, or `VTR_UPROF` names it |

## The runner

`tools/perf/counters/runner.ps1` runs as the system itself, in the scheduled task
`\vtr\counters-runner`, which one user may start and not change. It starts no program: it
records every thread switch of the machine with the counters, for at most 600 s, while
`uprof.py` runs the workload unelevated. The trace stays in a folder that only
administrators can read and is deleted; the counts of the one program named come out. So
any program of that user can learn the counts of any program's threads, by its file name.
That is all that installing it gives away.

It is installed together with the two Hyper-V runners: read the scripts, then
`tools/hyperv/install_line.py` prints the one line to paste, and with `--remove` the one
that takes all three away (`tools/hyperv/README.md`, "Installing it").

## The events

`tools/perf/counters/zen3.wprp` defines them, for family 0x19, model 0x21, stepping 0 only.
`register.ps1`, beside it, has Windows' `wpr.exe` enter them below
`HKLM\SYSTEM\CurrentControlSet\Control\WMI\ProfileSource`, where they stay over a restart.
It then compares what Windows kept with the file. Its exit status is the number of events
that are wrong, and `register.txt` beside it names them.

Copy both to a folder on a Windows drive (`%LOCALAPPDATA%\vtr-counters-install`), since an
elevated Windows program does not read WSL's files. Remove the folder afterwards.

```powershell
powershell -ExecutionPolicy Bypass -File register.ps1 -Remove   # elevated; before a change
powershell -ExecutionPolicy Bypass -File register.ps1           # elevated
powershell -ExecutionPolicy Bypass -File register.ps1 -Check    # not elevated
```

A new event: add it to `zen3.wprp` with a code up to 0xFF, a name that begins `AMD_`, and a
row in [counters.md](counters.md). Compare its count with the same code in WSL2 before
trusting it.
