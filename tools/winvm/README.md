# A Windows 11 in a virtual machine

For the first experiment of decision 0254: does Windows load an audio effect of ours, from
which form of installation and with which signature, and does its removal leave nothing?
It ran on 2026-12-25, with build 26300 of the evaluation, and took about an hour; the
record has the results. It is for trying each later Windows too, and the installer.

```sh
tools/check.py build -p windows-clang \
  quieter_effect,vendor_effect,contour_effect,contour,cut_off,plant
tools/winvm/winvm.py --home FOLDER --images FOLDER prove
tools/winvm/winvm.py --home FOLDER --images FOLDER run --iso WINDOWS.iso
tools/winvm/winvm.py --home FOLDER --images FOLDER ask QUESTION.ps1 THEN.ps1
```

The ISO is the evaluation of Windows 11 Enterprise, English, x64, which its user registers
for and downloads. `run` needs nobody: it sets Windows up, does the steps and prints what
it found. After a stop the same command goes on after the last finished part. `report`
prints what is known, `check` says what is missing, `delete` removes the machine. `run
--again PART` does a finished part again, and keeps the old results beside the new; `run
--only PART PART` does these alone. A run copies the built programs when it begins, so a
build in the meantime does not change what it tries.

`ask` is for one question to Windows, without a new step: each PowerShell script is one
start of the machine, the first on the snapshot `base` and each other on what the one
before left. It prints what the script says, and how much quieter the soft tone was if the
script played it (`Do-play`). A script may use all that `guest/job.ps1` has.

`link TARGET...` makes a program of the preset `windows-clang` that may listen beyond
loopback, for the machine alone:

```sh
tools/winvm/winvm.py --home FOLDER link porch_lamp_home
tools/winvm/winvm.py --home FOLDER ask QUESTION.ps1 \
  --with FOLDER/programs/porch_lamp_home.test-machine-only.exe
```

Each other Windows program of the tree is linked with a guard that ends it when it would
let another computer in, so that Windows' firewall asks nobody anything; the build's own
program keeps it. In this one `only_here.cpp` stands in its place: the first line that the
program prints says what it is, and on any computer but this machine it ends there, before
a constructor or `main` has run. `FOLDER` has to be outside of every checkout. A test that
steers the guard (`refuse_binds`) cannot be linked so.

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
| 8 | Contour turned by a user without administrator rights, before a restart and while a tone plays; loud bass at full and half volume; each form on another card, on USB; whether the effect is loaded for an output with 8 channels |
| 9 | the removal, with what Windows leaves of the extension cleaned up; a restart; the comparison with step 4 |
| 10 | a DLL without any signature, with the engine's process protected and not |

The parts named "contour.exe: ..." try `contour install` and `contour remove`, and each
says itself what is wrong, by a list that has to be empty:

| part | what it looks for |
|---|---|
| installed and removed | after a restart the voices are as far down as the bass needs room, and after the removal they are not; what is left of the registry, the settings, the files and the certificates; the volume; the help as `contour_help.out` has it |
| its curves | yellow, orange, red, the treble and no bass, each at 30, 60, 1000 and 10,000 Hz, against the levels that the effect is meant to have |
| its movement | the knob at five places, each heard with a struck note, as it hits and as it rings, against the levels that the effect computes; the same after a restart of the machine and of Windows' two services for sound; a program at 1 % of its own volume; no click in the seconds in which the knob is turned |
| its loud level | a voice beside loud beats: 3 dB down as it begins, down to where the beats fit, and 3 dB again after a pause; the voice at one level while the other knobs are turned |
| cut off, the power goes | the program killed, or the machine switched off, after each step; then `contour remove` |
| the card begins anew, the card is taken out | the card's driver installed again; the card gone and back, and removed while it is gone |
| other cards | a card on USB, two cards, two of one model, one with a microphone |
| beside a maker's effect | each way that a driver has to name one: heard together, or refused with nothing changed |
| without rights, planted files | Windows' question answered with no and with yes; programs that wait in the folder, on the path and in the environment |
| while it plays, sleep, an hour | the knobs, on and off during a tone; the machine asleep; an hour of sound |

Not done by it: spatial sound, which a person switches on in the settings, and sound of
more than two channels, which QEMU cannot record. If a pack is not heard, the report names
the pictures of the settings, where it would have to be chosen. Each start leaves a
picture for each half minute.

## Files

- `winvm.py`: the command. `experiment.py`: the steps, and what their results mean.
- `machine.py`: QEMU, the TPM, snapshots, the limits. `stick.py`: the USB stick.
- `disc.py`: which Windows an ISO holds; `run` refuses any but the evaluation. It also
  runs alone.
- `sound.py`: writes tones and measures them in a recording. It also runs alone.
- `answer.py`: the answer file for the setup, and its check against Microsoft's pages.
- `installer.py`: the parts for the program that installs, and what it has to know of
  Windows: a vendor's effect that its driver names alone, and loud bass without an effect.
- `infs.py`: the installation files of each form, and the catalogues' lists.
- `guest/agent.ps1`, `guest/job.ps1`, `guest/installer.ps1`: what runs inside. They refuse
  any other computer.
- `for_machine.py`: what `link` does. `only_here.cpp`: the guard of the programs it makes.
- `proof.py`: what `prove` shows. `on_windows.py`, `inf_read.cpp`: what this computer's
  Windows can say of the files, which it only reads.

The effects are in `examples/contour-windows/machine/`, with `cut_off`, which stops an
installation after a step, and `plant`, a DLL that says when a program has loaded it.
`signtool` and `makecat` come from
the Windows SDK, and go into the machine only.

## Verification

- `tools/tests/test_winvm.py`, with its mutations in `tools/tests/winvm_mutations.json`:
  the measuring, the limits, the files, and the order of the steps against a model of
  Windows.
- `tools/tests/test_winvm_link.py`, its mutations in the same file: `link` puts the
  machine's guard where the other stood, leaves the build as it was, and refuses a folder
  in a checkout. Tried by hand, in a program without network code: `only_here.cpp` ends it
  before its constructors unless the computer's name and maker are both the machine's. No
  linked program has run in the machine yet.
- `winvm.py prove` (about a minute) starts the machine 12 times. Secure Boot refuses an
  unsigned program and starts one of Microsoft's; the firmware measures into the TPM; a
  tone that is played on the sound card is in the recording at its level; a small Linux
  finds a TPM 2.0 and no network, reads the stick and writes to it; a snapshot comes back.
- `on_windows.py FOLDER`: Windows' own reader gives back each line of the INF files,
  `makecat` makes the catalogues, PowerShell parses the scripts. It installs and signs
  nothing.

What `job.ps1` does inside Windows is shown by `run` alone, and no test looks at it.
