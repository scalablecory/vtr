---
paths:
  - "**/README.md"
  - "**/CHANGELOG.md"
---

# Component READMEs and CHANGELOGs

`tools/check-release/check_release.py` (run by `check.py gate` and `ci.sh release`)
enforces the fields listed in its docstring: the `Status:` line, the ownership, "Not
supported" and "Verification" sections, the `Untrusted input:` and `Footprint gate:`
lines, `## Files`, and the CHANGELOG entry. The list is not repeated here.

## Sections, in order

Copy the shape of `libraries/net/phy/README.md`:

- Status line: `Status: experimental (0.1.0).` (decision 0003 has the levels).
- An opening of two to four sentences: what the library is for and what it is not.
- A short feature list, one line each, no file paths; then the API entry points.
- `## Files`: one list item per header and source file saying what lives there
  (`` - `include/vtr/<name>/x.hpp`: ... ``); required once headers plus `src/` exceed three
  files.
- Ownership, cancellation and allocation.
- "Limits and frames": every fixed limit, what allocates, coroutine frames per operation,
  measured where a test can check the count.
- "Known hazards" (`plan/rules.md`, "What implemented means" item 5): "None known" with
  the reason when there are none.
- "Not supported", then "Verification".

## What a README says

- What the component is now. History goes to the CHANGELOG; plans go to the phase file.
- A decision is cited by number, without its status (`plan/rules.md`, "Library
  obligations").
- First benchmark numbers with the machine and its load.

## CHANGELOG

An entry for each `project()` version; a new library starts at `0.1.0`, experimental.
Entries keep what was true at their release.
