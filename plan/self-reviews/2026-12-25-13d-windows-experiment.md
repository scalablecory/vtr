# Self-review: the effect in a real Windows 11

## 1. Header

- 2026-12-25, phase 13d section 6, decision 0254: its first experiment, steps 1 to 10.
- Task: a Windows 11 in QEMU that tries our audio effect by itself, then the run, mending
  what stops it, and the results in the record.
- Merged as `6ea6af211`, without conflicts or changes by the lead. The preparation was
  merged before it (`42fdb1d58`).

## 2. Process

- **The preparation paid.** Setup, Secure Boot, TPM and recording worked at the first
  start with a real Windows, because `winvm.py prove` had shown each of them with a small
  Linux. What `prove` could not reach, the PowerShell of `guest/job.ps1`, is where nearly
  all faults of the scripts were.
- **The rehearsal should have been part of the tool.** A scratch script ran every kind of
  step in one start, after the baseline's first run. Its four starts found most faults of
  `job.ps1`, which the full run would have met one by one, each after a restored snapshot.
- **A knob should have been the second thing to try, not the eighth.** The step order of
  the record puts all forms, both signing modes, the vendor's effect and the removal
  before the first setting. The only defect of the library was behind that last step.
- **The removal's comparison should have been read, not counted.** "214 places differ"
  stood in the first full run, and I explained it by the output's new identity. That was
  true for most of it, and hid that our own entries stayed and that Windows' own effects
  did not come back. A count that I had to explain was a list that I had to read.

## 3. Inefficiency

The machine was started 120 times between 09:36 and 12:15.

- The full run took about 50 minutes. Parts of it ran three more times: the removal twice,
  and Contour three times. One of these was only because I had put the knob before the
  loud bass, so the loud bass ran with the boost turned to 0 and measured nothing.
- 5.1 took five starts and gave no number. QEMU's `wavaudio.c` and `audio-mixeng-be.c` say
  in ten minutes of reading that it records two channels at most.
  `.claude/rules/drivers.md` has the rule ("read its source" before a test on a QEMU
  device); I had applied it to the firmware and not to the sound.
- The packs took about 35 starts with their removals and variations. After the second
  refusal the reading of Windows' own pack, which is a placeholder, should have ended it.

## 4. Rework

| what | cause |
|---|---|
| the effect asked the wrong device for its store | I took the name `nSoftwareIoDeviceInCollection` for the output, and wrote the test's engine from the same reading. A test host written by the author of the object proves only that both agree |
| `job.ps1`: positional parameters, `Import-Certificate` without a store, a wait that ended at once | PowerShell was only parsed before, never run |
| signtool did not start | its manifest names files that I had not copied; I copied by guess and not by its manifest |
| `sound.py` took a six-channel header that QEMU does not write for such a stream | its exception was made from the source's line and not from a file |
| `ends` found no tone at the start | another sound of Windows came first; the test's recording had silence there only |
| the README and the record said "untested" in many places | results were spread over seven texts; I rewrote them at the end, in one pass, which was right |

## 5. The work product

- `tools/winvm/` is the right shape for more than this: a home, an images folder, steps as
  JSON, parts that resume. The installer can be tried with a new step that runs
  `contour.exe install`. `experiment.py` is then two things, the way to run steps and this
  one experiment; split it when the installer's steps come, not before.
- `infs.py` has what an installer must write, in Python. It will exist again in C++. The
  Python stays as the reference: a test can compare the texts of both.
- `Do-remove` in `job.ps1` is the first form of `contour remove`, and no test looks at its
  rule "only what is ours". In C++ that is a function from a list of values to a list of
  changes, which a test can hold against vendors' keys.

## 6. Scripts and tools

- `probe.py` (scratch, about 40 lines): one PowerShell script in the machine from a
  snapshot, with its output. I used it, `ask.py` and `stores.py` for a dozen questions. It
  belongs in the tool as `winvm.py ask SCRIPT.ps1 [--from base]`. The installer will need
  it at once.
- `again.py` (scratch): forgets named parts of `results.json`. As
  `winvm.py run --again PART` it would have saved a file outside the tool.
- The four other forms of the pack and the loud bass without an effect came from scratch
  scripts, so the record has two results that the committed tool cannot repeat. The second
  is one more step in `contour`.
- `mutate.py --since origin/main` picked 52 of 73 entries because a helper header of the
  tests had changed (11 to 26 minutes). I ran 7 by hand. A list of the cases that use the
  changed function would be the useful middle.

## 7. Instructions

- The brief's "record a time-out's cause before you call it a refusal by Windows" was good: no
  result here rests on a time-out.
- "Tell the lead at (a) and (b)" was right too. It cost nothing, and the main answer was
  there long before the report.
- `.claude/rules/tests.md` says that a stand-in refuses what the system is documented to
  refuse. It says nothing of what the documents leave open. Ours looked as sure as the rest.

## 8. How I would begin the installer (0254 items 17 and 18)

Nothing in this section was tried, but for what it says was seen.

**First question: is a signature needed at all?** In the experiment the engine played a DLL
without any signature. Only Windows' driver installation wanted the signed catalogue. And the
removal has to edit the card's keys anyway, which an administrator could do. So an installer
might write the same entries itself: the effect's class, and its place in the list of the
card. Then no certificate is made, and the PC trusts nobody new. That is the largest cost to
the owner, so it is worth two starts of the machine before anything about signing.

- Against it: it is not Microsoft's documented way, and a new version of the card's driver
  probably drops our entries. Item 19 rules out the output's `FxProperties`; these are the
  card's keys and not those, but the reason (what others changed meanwhile) is close. So the
  lead decides after the probe, with both ways known.

**If the driver package stays, signing without the SDK,** in the order of cost:

1. **PowerShell in the machine, one start:** `New-SelfSignedCertificate`, `New-FileCatalog`,
   `Set-AuthenticodeSignature`, then `pnputil`. Ask first whether driver installation takes
   such a catalogue: ours from `makecat` names the Windows version (`OSAttr`) and each file,
   and `New-FileCatalog` has no parameter for that that I know of. Ask also whether
   `Set-AuthenticodeSignature` signs a `.cat`. A no costs ten lines.
2. **Windows' own calls from C++,** which I expect to be the answer: the `CryptCAT` functions
   of `wintrust.dll` write a catalogue with any attribute, and `SignerSignEx` of
   `mssign32.dll` signs. I believe that both are in every Windows and that `makecat` and
   `signtool` stand on them; read the reference and look in the machine first. The test:
   the same members and attributes as `makecat`'s catalogue.
3. **Our own writer** last: a catalogue is a signed list in DER. It is the most code, and code
   whose mistakes matter. Its only gain is that it needs no Windows, which nobody asked for.

The key is made as not exportable and deleted right after signing. To be shown: that the
package still installs, and still plays after a restart, when the key is gone, and what
happens when the certificate runs out.

**What can fail the whole,** the likeliest first:

1. **The owner's Windows is not this one.** All results are from one evaluation of Enterprise
   without a network. A home edition may have Smart App Control, which stops programs that
   nobody known has signed; that would hit `contour.exe` and the DLL both, whatever we do
   about catalogues (general knowledge). An older or newer build may ask the engine's files
   for a signature after all. To find out before writing code: the edition, the build and that
   switch on their PC, which can be read without changing anything, if the owner agrees.
2. **The real card's driver.** The experiment's card had no effects of its own. A vendor's
   driver may name one effect without a list. Adding a list beside it could silence theirs.
   That is a probe in the machine: a vendor's INF of ours in the old form.
3. **The removal.** It must work after a crash in the middle, after a driver update, and when
   the card is unplugged. I would write it first, with a file that says what was done, and
   run it after each step of an installation that was stopped there.
4. **Signing.** It costs work, and does not fail the whole: there are three ways, and perhaps
   it is not needed.

Then the order: the probe without a signature; the vendor's old form; `remove`; `install`;
hours of sound; and only then the question to the owner about their PC.

## 9. Recommendations

- **tool:** `winvm.py ask SCRIPT.ps1` and `run --again PART`, with the installer's first item.
- **tool:** the loud bass without an effect as a step of `contour` in `experiment.py`.
- **rule** (`tests.md`): a stand-in for a system marks what its author assumed and the
  documents do not say, and the first run in the real system checks these marks first.
- **rule** (`tests.md`): a comparison before and after is read as a list at its first run; a
  count is for the runs after that.
- **plan** (13d section 6): two items before `contour install`: the probe without a signed
  package, and a vendor's effect that is named without a list.
- **prompt:** in an experiment with steps, try the whole path once with the likeliest form
  (install, play, turn, remove) before the variations.
