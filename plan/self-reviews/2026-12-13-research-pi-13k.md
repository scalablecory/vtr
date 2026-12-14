# Self-review: phase 13k, research for the Raspberry Pi 4B and 5 items (1, 8-18, 23)

## 1. Header
- **Date:** 2026-12-13.
- **Task:** text-only groundwork for 13k's Pi items: `research/hardware-ready-13k-pi.md`
  and a row in `research/README.md`. No builds.
- **Plan items:** `plan/phase-13k-hardware-ready.md` items 1, 8 to 18 and 23. Nothing
  ticked; the lead wrote the plan changes.
- **Branch:** `worktree-agent-a5cf2fe4b5a726720`. The work is `cbad263e`, the merge of
  main is `bc7b0ebd`, and the FORMAT.md pass is `1073dadf`. The lead fast-forwarded main
  and then committed `7f03c586` with the plan changes.
- **Lead's merge notes:** a fast-forward with no fixes, and docs_check passes. Every
  finding went into 13k items 8-17 and 23, with the two-lane order. Item 13's home for
  the PHY's vendor registers is decided: a new hal/broadcom.

## 2. Process
- **Order:**
  1. The phase file, then drivers-13f.md's header, OTP and RP1 sections, then vtr's
     READMEs: aarch64-kernel, bcm2835, cadence, arm, xhci, net/phy.
  2. Pinned primary sources fetched into the scratchpad with `curl` and `gh api`, and
     grepped there.
  3. QEMU probes.
  4. Writing.
- **What paid off:**
  - Running QEMU rather than reading boot.c. The table of entry levels came from five
    `info registers` runs. Reading the source alone would have missed two facts: `-bios`
    starts at reset vector 0, and the `-device loader` path enters at EL3 with x0 = 0.
  - Reading QEMU's `raspi4b.c`. That is how I found the device-tree surgery that deletes
    the PCIe, RNG200, thermal and GENET nodes, which reshapes items 11 and 14.
  - Checking vtr's own READMEs. The net/phy rule against vendor registers became the
    item 13 decision.
- **What I would change:**
  - Pin every repository's commit in one step at the start. I pinned them as I went.
  - Re-read every `file:line` in a single pass before writing. My pass after the draft
    corrected six references: bcm2712.dtsi `atf@0` and the reset ids, three
    pcie-brcmstb.c lines, and the RP1 table range. Each was off by a few lines because I
    had written them from my notes, not from the file.
  - Check main's FORMAT.md before writing. I read it at the start, but main changed it
    while I worked (other projects' paths now in plain text), and that cost a full
    rewrite of the document.

## 3. Inefficiency
- **The rewrite for the FORMAT.md change: about 35k output tokens.** I wrote the
  document again through Write, because the hook forbids copying a computed file into
  the checkout. Replacing 140 distinct spans one by one with Edit was the only other
  option, and it was worse.
- **404s on guessed Linux paths:** `drivers/firmware/rp1.c` (really rp1-fw.c),
  `irq-bcm2712-l2.c`, `bcm2712d0.dtsi`, and raw paths in the documentation repository.
  Each cost a round trip. Listing the directory first with `gh api` would have avoided
  them.
- **Arm developer pages:** time spent on pages that render with JavaScript and never
  returned the TRM. One failed attempt should have been the cue to record "not fetched"
  and move on.
- **Context compaction mid-task:** research filled the context before the document was
  written. The summary carried the findings, but writing earlier would have kept them in
  context. A draft per item as research finished would have avoided the risk.

## 4. Rework
- **Six wrong `file:line` references**, corrected before the first commit. Cause:
  citations written from notes. FORMAT.md now requires a re-read at the pinned commit;
  I did it, late.
- **The research/README.md merge conflict.** Cause: the wireless, exceptions and
  allocator rows landed on main meanwhile. I resolved it by path order, which is the
  table's rule.
- **The backtick rewrite** (see section 3). Cause: a rule added to main while I worked.
  The merge check before reporting caught it, as intended.
- **Item 8 overlapped the wireless note**, which was written in parallel. I deferred the
  Wi-Fi and Bluetooth rows to it in the merge commit.

## 5. The work product
- **Shape:** the document follows drivers-13f.md's per-item sections. The "Changes this
  research suggests" section near the top was what the lead used. It worked; keep it.
- **Size:** about 1,040 lines, long for a lookup document. Items 12 and 16 make up a
  third of it. Splitting per board is possible but not worth it: workers read one item's
  section.
- **Weak spots:**
  - The inbound-window offsets in item 12 are deferred to Linux's macros rather than
    listed.
  - Several facts are leads only: the armstub word offsets, the Pi 5's entry level,
    where RP1's firmware lives, and the BCM2711 lacking AES.
  - The errata list rests on TF-A and Linux, not on the SDENs.

  The workers on items 9, 10 and 12 must close these first; the document says so.

## 6. Scripts and tools
- **The backtick transform** (unbacktick.py in the scratchpad). It took a document and
  vtr's root, and removed backticks from spans that look like another project's path and
  do not exist in vtr. Proposal: a `tools/check-deps/docs_check.py --foreign-paths` mode
  that lists such spans as warnings, so a research worker sees them while writing. A
  fixer that rewrites files would conflict with the no-shell-edits rule, so it should
  only list them.
- **A citation checker.** I ran grep by hand for each `file:line` against the downloaded
  copies, repeatedly. Proposal: a research/tools script, cite_check.py, taking a document
  and a map from project name to a local checkout at the pinned commit. It would print
  each `name:line` whose line is out of range or whose quoted text is not on the cited
  lines. It would have caught the six off-by-a-few references in one run.
- **`qemu_run.py` has no "inspect" mode.** I needed `-S -monitor stdio` with a scripted
  `info qtree` / `info registers` and a timeout. I ran raw QEMU by hand each time. A
  `qemu_run.py --monitor "info registers" --machine raspi4b --image X` mode would make
  these probes repeatable and short.

## 7. Instructions
- **The brief's "Proposed new paths are plain text, not backticks (docs_check)"** was
  right, but it said nothing about foreign paths, which main's FORMAT.md then added. A
  brief for research should cite FORMAT.md, not restate part of it.
- **vtr-worker.md, "Before you report, merge main into your branch"** caught the FORMAT
  change. It cost one rewrite, but it was correct.
- **The edit rule ("no script, cp or redirect writes into the checkout")** makes a
  mechanical transform of a long document cost its whole length in output. A check that
  only reports (section 6) avoids needing the transform.

## 8. Recommendations
- **script:** add a mode to docs_check that warns on backticked spans that look like
  another project's path.
- **script:** cite_check.py, which checks each `file:line` against pinned local
  checkouts.
- **script:** add a monitor or inspect mode to `qemu_run.py` for `info qtree`,
  `info mtree` and `info registers` probes.
- **skill/prompt:** a research brief tells the worker to draft each item's section as
  soon as its research is done, so a context compaction never holds all findings only
  in a summary.
- **prompt:** a research brief cites FORMAT.md in full rather than quoting one of its
  rules.
