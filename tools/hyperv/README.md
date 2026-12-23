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
- `--event SECONDS:ACTION` does something to the running VM: `remove-adapter`,
  `add-adapter`, `disconnect-adapter`, `connect-adapter`, `add-disk` (blank, 64 MiB),
  `remove-disk`, `suspend`, `resume`, `reset`.
- The VM is deleted after each run, and one run goes on at a time.
- WSL cannot reach the VM's address: Windows does not route between the two networks. A
  client on Windows can, such as its `curl.exe`. What the console has said so far is in
  `out\ID\console.txt` in the runner's folder while the run goes on.

## What the runner may do

`runner.ps1` runs elevated, as the scheduled task `\vtr\hyperv-runner`. It takes no command
line: it reads one request from the inbox and refuses whatever it does not know. It touches
one VM, `vtr-test`, and only if that carries its mark. It boots a private copy of the image,
which has to be a fixed VHDX with no parent. It and its results are in
`C:\Program Files\vtr-hyperv`, where only an administrator can change them.

So any program of that user can boot an image in that VM, on the Default Switch. That is
the whole of what installing it gives away.

## What the installed runner cannot do

The copy of `runner.ps1` here has these changes, and the installed one does not yet: it is
the older. None of them has run: only the installed copy may be started. Test each on the
host once it is installed.

- **The console after a reset.** Nothing that an image prints after a reset arrives, by the
  guest (`platform::reset()`) or by `--event SECONDS:reset`; Hyper-V's log shows the reset
  and the next boot. The runner reads one connection to the pipe and never opens another.
  Changed: it connects again while the VM is on. That the pipe breaks at a reset is read
  from the code, not seen: if it only goes silent, this does not help.
- **The last lines before the VM turns off.** Seen twice: the console ended in the middle of
  a line that the image had printed whole. The runner looked at the VM's state and left what
  was still in the pipe. Changed: it ends only after a look at the pipe that found nothing.
- **An adapter that comes back with its address.** `add-adapter` makes one with a new
  address, always. Changed: `restore-adapter` adds one with the address of the last removed.
- **A console that nobody reads.** The runner reads the pipe all the time, so what the image
  does when it is full does not show. Changed: `stop-reading` leaves the pipe connected and
  full until `read-again`. A pipe that nobody ever connects still cannot be tried.

An image that resets by itself does so for as long as the run lasts, and each reset is a
line in the host's event log. Let it wait before each, and give the run a short `--seconds`
and an `--until`.

## Installing it

Read `runner.ps1` and `install.ps1`, put copies in a folder on a Windows drive, and take the
hash of the runner you read (`sha256sum`). Then, in an elevated PowerShell of the user who
will run images:

```powershell
powershell -ExecutionPolicy Bypass -File install.ps1 -User DOMAIN\name `
  -Inbox C:\path\to\inbox -Sha256 HASH
```

The same with `-Remove` takes the task and the folder away, results included. A new version
of `runner.ps1` is installed by removing the old one first.

## Files

- `hv_run.py`: the half in WSL. Tests: `tools/tests/test_hv_run.py`.
- `runner.ps1`: the elevated half.
- `install.ps1`: installs or removes it.
