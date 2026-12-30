# Images on a real Hyper-V, from WSL

`hv_run.py` boots a VHDX in a Generation 2 VM on the Windows host of this WSL and prints
what the image wrote to COM1. Making a VM needs elevation, so a small runner is installed
once, by an administrator who has read it. After that no run asks for anything.

```sh
python3 tools/image-builder/mkvhdx.py IMAGE.img IMAGE.vhdx
python3 tools/hyperv/hv_run.py IMAGE.vhdx --seconds 60 --expect "demo ok"
```

- `--until TEXT` ends the run as soon as the console says it. Text after it is lost.
- `--network` gives the VM an adapter on the Default Switch (NAT, with DHCP).
- `--event SECONDS:ACTION` does something to the running VM ("Actions").
- `--cores N` and `--memory MB` give it 1 to 8 processors and 64 to 4096 MiB.
- `--console-closed` starts it with nothing connected to its console.
- `--machine vtr-databases` boots it in the second VM, which can run beside the first one,
  `vtr-test` ("The two machines").
- The VM is deleted after each run, and each of the two has one run at a time.
- WSL cannot reach the VM's address: Windows does not route between the two networks. A
  client on Windows can, such as its `curl.exe`; a client in WSL goes through `relay.py`.
  What the console has said so far is in `out\ID\console.txt` in the runner's folder while
  the run goes on.

## The two machines

| | `vtr-test` | `vtr-databases` |
|---|---|---|
| For | images under test | the benchmark suite's databases (`benchmarks/suite/machine/`) |
| Longest run | 1 hour | 12 hours |
| Memory, at most | 4096 MiB | 4096 MiB |
| Processors, at most | 8 | 4 |
| Actions | yes | none |
| Second disk | none | blank, 16 GiB; its file grows as it is written, and is refused where the drive has less than 32 GiB free |
| Folder in `C:\Program Files` | `vtr-hyperv` | `vtr-hyperv-databases` |
| Task | `\vtr\hyperv-runner` | `\vtr\hyperv-databases` |

A request cannot name the machine or change a limit: both are in `runner.ps1`, and each
folder's `config.json` says which machine it has.

## Actions

Each acts on `vtr-test` alone, and what it makes goes with the VM.

| Action | What it does to the VM |
|---|---|
| `remove-adapter` | takes its network adapter away |
| `add-adapter` | gives it one on the Default Switch, with a new address |
| `restore-adapter` | the same, with the address of the one removed last |
| `disconnect-adapter` | unplugs the adapter from the switch |
| `connect-adapter` | plugs it into the Default Switch |
| `tag-adapter` | puts the adapter's port into VLAN 2, so that nothing on the switch answers; the VM sees no tag |
| `trunk-adapter` | lets the adapter's port carry tags 1 to 100, and untagged frames as before |
| `untag-adapter` | takes both back |
| `add-disk` | adds a blank disk of 64 MiB, which the VM may write |
| `add-read-only-disk` | the same, from a file marked read-only; Hyper-V refused it |
| `swap-disk` | puts another blank disk in the added one's place; Hyper-V refused it |
| `grow-disk` | makes the added disk 64 MiB larger, at most 512 MiB |
| `remove-disk` | takes the added disk away |
| `add-dvd` | adds a DVD drive with nothing in it |
| `remove-dvd` | takes that drive away |
| `suspend` | pauses the VM |
| `resume` | lets it go on |
| `reset` | resets it |
| `stop-reading` | nothing: the runner stays connected to its console and stops reading |
| `read-again` | nothing: the runner reads on |
| `close-console` | nothing: the runner disconnects from its console |
| `open-console` | nothing: the runner connects to it again, or for the first time |
| `screenshot` | nothing: Hyper-V's own picture of its screen, scaled to 1024x768, goes to the run's folder; at most 8 in a run, and `--screens FOLDER` makes them PNG files |

What a refused action said is in the result's `events`.

A picture of Hyper-V's has 1,572,868 bytes: its whole length in four bytes, the high byte
first, then the pixels. The runner keeps what comes, up to 4 MiB. `hv_run.py` checks the
length, says what it found, and copies a picture that it cannot explain as it is.

## What the runner may do

`runner.ps1` runs elevated, as a scheduled task for each of the two machines. The tasks
give it no words: it reads one request from its inbox and refuses whatever it does not
know. It touches the one VM of its folder, and only if that carries its mark. It boots a
private copy of the image, which has to be a fixed VHDX with no parent. It and its results
are in its folder in `C:\Program Files`, where only an administrator can change them.

So any program of that user can boot an image in each of the two VMs, on the Default
Switch: the second for up to 12 hours, with 4 processors, 4 GiB of memory and 16 GiB of
disk. That is the whole of what installing it gives away.

## What the installed runner cannot do

On this PC (Windows build 26300) the runner installed on 2026-12-22 is an earlier one,
whose sha256 begins 4971ee14: it has `vtr-test` alone. What follows was seen with that
one.

- **The first text after a reset** is lost, until the runner has found the pipe again. In
  a run with five resets each boot after one lacked its beginning: three lines at best,
  and twice all up to and with the event log's first line. The runner looks again after 5
  ms, which is not what decides it; what does is not known. So never look for a boot's
  first lines after a reset, or count boots by them.
- **A whole console was empty once,** in 1 of 18 runs of an image that turns off after 0.6 s
  (2026-12-24, the first of them). Why is not known. Run such an image again before
  believing that it said nothing.
- **A disk that changes in place, or is write-protected.** Hyper-V refuses `swap-disk` and
  `add-read-only-disk`.
- **A larger MTU** is a setting of the host's switch, which the runner does not touch.
- **Saving the VM and starting it again**: deleting a saved VM is not tried, and a failure
  there would leave `vtr-test` behind.

An image that resets by itself does so for as long as the run lasts, and each reset is a
line in the host's event log. Let it wait before each, and give the run a short
`--seconds` and an `--until`.

## Installing it

Read `runner.ps1` and `install.ps1`, put copies in a folder on a Windows drive, and take
the hash of the runner you read (`sha256sum`). Then, in an elevated PowerShell of the user
who will run images:

```powershell
powershell -ExecutionPolicy Bypass -File install.ps1 -User DOMAIN\name `
  -Inbox C:\path\to\inbox -Sha256 HASH
```

The second machine's inbox is beside it, with `-databases` behind its name.

A new version is installed by the same command. It puts the new copies beside what is
there, asks each whether it could run here, and only then lets them take the old ones'
place. When a step fails, what was there before is back, and the message says so. Results
are kept. Starting it again does no harm. It refuses while a run goes on.

`-Remove` alone, elevated, takes both tasks and both folders away, results included, and a
VM of the runner's that a cut-off run left:

```powershell
powershell -ExecutionPolicy Bypass -File install.ps1 -Remove
```

The task starts the runner through `conhost.exe --headless`, so that no window opens. A task
installed before 2026-12-24 flashes one at each run: install it again.

## Files

- `hv_run.py`: the half in WSL. Tests: `tools/tests/test_hv_run.py`.
- `hv_traffic.py`: boots `web_app_hyperv_test` with it (`web_app_hyperv` for the mode
  `pages`) and sends it traffic with Windows' `curl.exe`, and with `relay.cpp`'s program
  for the echo, unelevated, to the address of that run only. Tests:
  `tools/tests/test_hv_traffic.py`.
- `hv_hello.py`: boots `hello_web_hyperv` with it and checks what hello_web's QEMU test
  checks, HTTP/2 and HTTP/3 included, once (`serve`) or beside the events (`events`), where
  too many failures or too long a silence fail the run. Tests:
  `tools/tests/test_hv_relay.py`.
- `relay.py`: the VM's address in a network namespace of WSL, for Linux clients; it builds
  `relay.cpp` with Clang 20 and the headers of Visual Studio's Build Tools.
- `relay.cpp`: the Windows program that `relay.py` starts, unelevated, for each
  connection. It takes an address of the Default Switch's network or a link-local one,
  never listens, and ends by itself.
- `runner.ps1`: the elevated half.
- `runner_check.ps1`: runs it unelevated on Windows, by hand, against a fake Hyper-V and a
  fake console: the order of the events, the console's resets and stalls, the clean-up. It
  does not show whether the real Hyper-V accepts each command.
- `install.ps1`: installs both copies of it or removes them.
- `install_check.ps1`: runs that unelevated on Windows, by hand, against a fake scheduler
  and a fake Hyper-V: over an older installation, after a cut-off one, and with steps that
  fail.
