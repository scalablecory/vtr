# A Windows 11 in a virtual machine

For the first experiment of decision 0254: does Windows load an audio effect of ours, from
which form of installation and with which signature, and does its removal leave nothing?
**It has not run: the Windows for it is not there yet.** What could be shown without one
is below.

```sh
tools/check.py build -p windows-clang quieter_effect,vendor_effect,contour_effect,contour
tools/winvm/winvm.py --home FOLDER --images FOLDER prove
tools/winvm/winvm.py --home FOLDER --images FOLDER run --iso WINDOWS.iso
```

The ISO is the evaluation of Windows 11 Enterprise, English, x64, which its user registers
for and downloads. `run` needs nobody: it sets Windows up, does the steps and prints what
it found. After a stop the same command goes on after the last finished part. `report`
prints what is known, `check` says what is missing, `delete` removes the machine.

## The machine

QEMU with KVM, firmware with Microsoft's keys and Secure Boot, a TPM 2.0 (`swtpm`), 6
processors, 8 GiB of memory, a disk of 64 GiB that grows as it fills. It has **no
network** and **no window**, and a sound card that plays into a WAV file, so nothing
sounds here. Nothing is installed or changed on the computer that runs it.

- `--images` holds the disk with its snapshots, at most 80 GiB, and stops the machine when
  its drive has less than 60 GiB free. It may be a folder of a Windows drive.
- `--home` holds the rest, at most 10 GiB: sockets, the TPM's state, recordings, results.
  It has to be in a file system of Linux, with a short path.
- Windows' account is `tester`, made by the answer file, with a password that is in
  `answer.py`. The machine is reachable by nobody. Diagnostic data is at the least that
  Enterprise allows, and no Microsoft account is asked for.

Each start is one job: the host writes it to a USB stick (a FAT image), the guest's agent
does it at the logon, writes its results there and switches the machine off. Then the host
reads the stick and measures the recording. A signature's certificate is made inside the
machine, and goes with it.

## The steps

| steps of the record | here |
|---|---|
| 4 | a tone recorded without an effect; the registry keys, driver store and certificates listed, twice, to know what Windows changes by itself; the snapshot `base` |
| 5, 6 | an effect that is 6 dB quieter, installed in each of three forms: an effect pack with an endpoint effect, one with a mode effect, an extension of the card's driver. First with Secure Boot, then in test mode |
| 7 | the same beside a "vendor's" effect of 3 dB: 9, 6, 3 or 0 dB say which of them run |
| 8 | Contour turned by a user without administrator rights; loud bass at full and half volume; each loudspeaker of 5.1 |
| 9 | the removal, a restart, the comparison with step 4 |
| 10 | a DLL without any signature, with the engine's process protected and not |

Not done by it: spatial sound, which a person switches on in the settings. An effect pack
may have to be chosen there too. If one is not heard, the report names the pictures of
that page. Each start leaves a picture for each half minute.

## Files

- `winvm.py`: the command. `experiment.py`: the steps, and what their results mean.
- `machine.py`: QEMU, the TPM, snapshots, the limits. `stick.py`: the USB stick.
- `disc.py`: which Windows an ISO holds; `run` refuses any but the evaluation. It also
  runs alone.
- `sound.py`: writes tones and measures them in a recording. It also runs alone.
- `answer.py`: the answer file for the setup, and its check against Microsoft's pages.
- `infs.py`: the installation files of each form, and the catalogues' lists.
- `guest/agent.ps1`, `guest/job.ps1`: what runs inside. They refuse any other computer.
- `proof.py`: what `prove` shows. `on_windows.py`, `inf_read.cpp`: what this computer's
  Windows can say of the files, which it only reads.

The effects are in `examples/contour-windows/machine/`. `signtool` and `makecat` come from
the Windows SDK, and go into the machine only.

## Verification

- `tools/tests/test_winvm.py`, with its mutations in `tools/tests/winvm_mutations.json`:
  the measuring, the limits, the files, and the order of the steps against a model of
  Windows.
- `winvm.py prove` (about a minute) starts the machine 12 times. Secure Boot refuses an
  unsigned program and starts one of Microsoft's; the firmware measures into the TPM; a
  tone that is played on the sound card is in the recording at its level; a small Linux
  finds a TPM 2.0 and no network, reads the stick and writes to it; a snapshot comes back.
- `on_windows.py FOLDER`: Windows' own reader gives back each line of the INF files,
  `makecat` makes the catalogues, PowerShell parses the scripts. It installs and signs
  nothing.

**Not shown by any of these:** that Windows' setup takes the answer file, that a step of
`job.ps1` does in Windows what it should, that Windows takes the INF files, and that it
plays through the 5.1 device.
