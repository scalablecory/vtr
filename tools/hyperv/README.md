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
- The VM is deleted after each run, and each of the two has one run at a time, whichever
  checkout starts it. Another one says since when the VM is in use, and gives up after two
  minutes with exit status 3.
- A run ended by SIGTERM, SIGHUP or Ctrl+C takes its image out of the inbox. Its VM, once
  started, goes on until its own end or its time.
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

`runner.ps1` runs as the system itself, in a scheduled task for each of the two machines.
The one user whom the installer names may start the tasks and read them, and not change
them. The tasks give the runner no words: it reads one request from the folder `in` beside
it, and refuses whatever it does not know. That folder is the only one where the user can
put files, and the runner refuses a file there that is a link, or has a second name
elsewhere. It touches the one VM of its folder, known by its mark or by where its files
are. It boots a private copy of the image, which has to be a fixed VHDX with no parent, no
log to play, and no larger than its file. It and its results are in its folder in
`C:\Program Files`, where only an administrator can change them.

What installing it gives away:

- Any program of that user can boot any image in each of the two VMs, on the Default
  Switch, without being asked: the second for up to 12 hours, with 4 processors, 4 GiB of
  memory and 16 GiB of disk. One that asks again and again has a VM that is always there.
  Its network traffic is this computer's.
- That user and administrators can read the results, which have all that the VMs' consoles
  said. Other users of this computer cannot.
- The runner looks at the drive's free space once, before the VM starts. Something else
  can fill the drive during a run, and the VM's disk grows by up to 16 GiB.
- When the user signs out, a run goes on until its time is up. When its task is stopped or
  the computer turns off in a run, nothing deletes the VM until the next run of that
  machine, `hv_run.py --check`, or `-Remove`. The VM does not start by itself.

It is no wall against a program of that user that wants an administrator's rights. While
somebody says yes to Windows' question, whatever already runs as that user can meddle with
what then starts, and Windows itself does not call that question a security boundary. The
runner is written so as not to be one way more.

## What the installed runner cannot do

On this PC (Windows build 26300) the runners of this directory are installed since
2026-12-30. What follows was seen with the one before them, which had `vtr-test` alone.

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

One line installs these two and the counters' runner of `tools/perf/uprof.py`
(`.claude/skills/profile-uprof/setup.md` says what that one gives away). Read
`runner.ps1`, `tools/perf/counters/runner.ps1` and `install.ps1`. Then, in WSL:

```sh
tools/hyperv/install_line.py
```

It copies the three to `%LOCALAPPDATA%\vtr-install` and prints one line. Paste that into a
PowerShell window of the user who will run images, and say yes when Windows asks. A second
window installs, says what it did, and stays open until Enter. The line has the sha256 of
each file, so a copy that was changed meanwhile does not run.

A new version is installed the same way. First every task and folder with one of our names
is deleted, whoever made it: a run that goes on is stopped, and the results in those
folders go too, so copy what you want to keep. Then the three are put in, and each is
started once by its task with a request for an answer alone. Only when all have answered
may the user start them and put files into `in`. When a step fails, all of it is deleted
again, and the last lines say what failed and that nothing is installed, or what could not
be deleted. The same line can be pasted again after that, and after a window that was
closed in the middle.

Afterwards, as the user, `hv_run.py --check` and `hv_run.py --check --machine
vtr-databases` ask the same and start no VM.

`tools/hyperv/install_line.py --remove` prints the line that takes all three tasks and
folders away, results included, and a VM or a recording that a cut-off run left.

**A task that an administrator may not delete.** The scheduler looks at the rights of a
task's file, `C:\Windows\System32\Tasks\vtr\NAME`. The first installation over an older
one (2026-12-30) failed with `NOT deleted: the task \vtr\hyperv-runner (Access is
denied)`: the old file let the user read it and nobody else, not even the administrators
whom it belonged to. `install.ps1` now gives administrators the rights to the files of our
three tasks before it deletes them. That part has run against a fake scheduler alone; what
helped that day was the same change by hand. If the message comes again, in a PowerShell
window that runs as administrator, for the task that it names:

```powershell
icacls C:\Windows\System32\Tasks\vtr\hyperv-runner /grant '*S-1-5-32-544:F'
schtasks /delete /tn \vtr\hyperv-runner /f
```

Then paste the line once more. When `icacls` is refused too, the file belongs to somebody
else: find out who made it before you go on.

A look before an installation compares more than the sha256 of the new files. For each of
our three tasks that is there already it looks who owns the task's file, and whether
administrators have the full right to it (`cmd /c dir /q` and `icacls` with the path
alone, both as administrator). Without that right an installer from before this
change fails at its first step.

An installation from before 2026-12-30 read its requests from a folder of the user's,
which nothing reads any more and which can be deleted.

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
- `hv_signals.py FOLDER`: counts in two minutes how often `web_app_hyperv_test` signals
  the host for a frame that it sends, for short answers, longer ones and a stream. Tests:
  `tools/tests/test_hv_signals.py`.
- `relay.py`: the VM's address in a network namespace of WSL, for Linux clients; it builds
  `relay.cpp` with Clang 20 and the headers of Visual Studio's Build Tools.
- `relay.cpp`: the Windows program that `relay.py` starts, unelevated, for each
  connection. It takes an address of the Default Switch's network or a link-local one,
  never listens, and ends by itself.
- `runner.ps1`: the half that runs as the system.
- `runner_check.ps1`: runs it unelevated on Windows, by hand, against a fake Hyper-V and a
  fake console: the order of the events, the console's resets and stalls, the clean-up. It
  does not show whether the real Hyper-V accepts each command.
- `install.ps1`: installs both copies of it and the counters' runner, or removes them.
- `install_line.py`: prints the line that runs it. Tests:
  `tools/tests/test_install_line.py`.
- `install_check.ps1`: runs that unelevated on Windows, by hand, against a fake scheduler
  and a fake Hyper-V: over an older installation, over a task that a stranger planted,
  with steps that fail, and after a window that was closed before each step.
