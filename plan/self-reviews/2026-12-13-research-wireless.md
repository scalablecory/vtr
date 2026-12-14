# Self-review: phase 13k, research for the wireless items (19, 20, 22)

## 1. Header
- **Date:** 2026-12-13.
- **Task:** text-only groundwork for 13k items 19 (CYW43xx Wi-Fi with WPA2/WPA3), 20
  (Bluetooth) and 22 (ESP32 and Espressif's QEMU fork): `research/hardware-ready-13k-wireless.md`
  and a row in `research/README.md`. No builds.
- **Plan items:** `plan/phase-13k-hardware-ready.md` items 19, 20 and 22. Nothing ticked:
  groundwork, and the plan files were the lead's.
- **Branch:** `worktree-agent-a613b3db4ca369226`; work `97e6f6cc`, merge of main `295b3f29`;
  the lead merged at `a0d0de43`.
- **Lead's merge notes:** `research/README.md` is now sorted by path and the lead placed
  the row in order (my merge had resolved a conflict there by appending). docs_check now
  scans untracked files. Every finding went into 13k items 8, 19, 20 and 22, and 13c's BLE
  peer became btvirt over a socket.

## 2. Process
- **Order:** the three named documents, then vtr's own crypto README and headers, the
  decisions 0041 and 0045, and the host's state (module, `/dev/vhci`, user namespaces,
  installed tools). Then primary sources fetched raw into the scratchpad with `curl` and
  `gh api` and grepped there, never printed whole. Web search and WebFetch were used twice
  (Espressif's feature table, a datasheet location).
- **What paid off:** fetching source files to disk and grepping them gave exact
  `file:line` citations at pinned revisions, cheaply. Three of the top findings came from
  first-hand artefacts rather than drivers: `strings` on the firmware images (which image
  has `extsae` and `mfp`), the RPi firmware symlink map (the 3B runs the 43436s image), and
  the `rpi-brcmfmac.conf` that disables the firmware supplicant. Checking vtr's own state
  (the PL011 stream's "Not supported" list, `firmware.hpp`, crypto's "Not supported")
  turned research facts into plan changes.
- **What I would change:** check the host's tool state first, in one command, before
  planning the hwsim and btvirt sections: I learned late that hostapd, libnl headers and
  btvirt are absent, and wrote around it.

## 3. Inefficiency
- **Wrong raw URLs:** `mac80211_hwsim.c` moved to `virtual/mac80211_hwsim_main.c`; two
  404s (the first hidden by `curl -f` writing nothing) before listing the directory with
  `gh api contents`. Listing first would have saved three calls.
- **The ESP GPIO check took five calls** (fetching each SoC's gpio file to find which set
  `out_off`); one `gh api search/code` or fetching the tree once and grepping a shallow
  sparse clone would have been one step.
- **The WHD licence detour** (four calls across tags) bought a one-line caveat that the
  document did not finally need. It should have been cut after the first EULA hit.
- No long jobs; nothing waited on builds.

## 4. Rework
- **Three citation fixes before committing** (a function cited without its line, a
  btvirt line range guessed from a usage block, a PL011 FIFO depth from memory that the
  BCM2835 does not have). Cause: writing from memory of an earlier grep. Caught by
  re-grepping each cited name before commit; cheap, but a final citation pass should be
  routine, not luck.
- **The README conflict:** my merge resolved it by keeping both blocks in file order; the
  lead re-sorted. Cause: I did not notice the table had become, or should be, sorted
  (`.claude/rules/plan.md` says hand-kept index tables are sorted; I read that rule and
  did not apply it to `research/README.md`).

## 5. The work product
- The document is long (about 600 lines) but sectioned per item with a findings list
  and a "what changes the plan" section, which is what the lead used. A per-item split
  (three files) would merge better when items are taken by different workers; not worth
  doing now.
- Weak spots: the 802.11 clause numbers are recalled and marked "(check)"; the 43436
  image's features are unknown; the medium-injection design for hostapd (no second radio)
  is unproven. Each is marked, but the worker on item 19 must close them first.
- The crypto gap table is the most load-bearing part; it was built from the crypto
  README and headers, not from running anything, so "P-256 ops exist in `detail/`" is a
  reading, not a test.

## 6. Scripts and tools
- **fetch-at-rev** (proposed `tools/research/fetch.py REPO REV PATH... --into DIR`):
  fetch files from GitHub or kernel.org at a pinned revision, record the revision in a
  manifest, list the directory on a 404. I ran `curl`/`gh api` about 40 times with
  hand-built URLs; the manifest would also produce the document's "Observed" line.
- **host-capabilities** (proposed `tools/lab/host_caps.py`): one line each for loaded or
  available kernel modules (`mac80211_hwsim`, `hci_vhci`), device node modes, user
  namespace sysctls, and installed peers (hostapd, wpa_supplicant, btvirt, dnsmasq,
  QEMU builds). I ran five separate commands for this; other research workers will too.
- `docs_check.py` did not tell me the research table was meant to be sorted; if it is a
  rule, a sorted-rows check would catch it (the lead says docs_check changed meanwhile).

## 7. Instructions
- The brief was clear and well bounded ("cite 13f, don't repeat it", "plain text for
  proposed paths"); nothing in it was wrong.
- `research/FORMAT.md` says nothing about pinning revisions in "Observed" when sources
  are fetched live; I followed drivers-13f.md's example. A sentence in FORMAT.md ("give
  the commit of each fetched tree") would make it a rule.
- The vtr-worker report section asks for "QEMU runs" and "mutations" lines; for research
  tasks the "none: text only" form covers it, which worked.

## 8. Recommendations
- **script:** `tools/research/fetch.py` (fetch at a pinned revision with a manifest).
- **script:** `tools/lab/host_caps.py` (privileged-peer and module availability in one
  report), cited by research briefs and by tests that skip on absence.
- **rule:** FORMAT.md: pin every fetched source tree by commit in "Observed"; re-grep
  every `file:line` before committing.
- **check:** if research/README.md's table is sorted by path, docs_check enforces it.
- **prompt:** research briefs could name the host-state questions up front (which
  privileged tools exist), so the worker checks them first.
