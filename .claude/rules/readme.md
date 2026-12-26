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

Prose is wrapped at 90 characters (tables are not); `tools/lint/rewrap.py FILE LINE`
refills a paragraph or list item after an edit.

## Sections, in order

Copy the shape of `libraries/net/phy/README.md`; the skeleton is
`.claude/skills/new-library/readme-template.md`:

- Status line: `Status: experimental (0.1.0).` (decision 0003 has the levels).
- A `Names:` line: ``Names: target `vtr::<name>`, include `<vtr/<dir>/...>`, namespace
  `vtr::<ns>`.``, true to the CMake target, the include directory and the namespace the
  headers open; add the area when it could mislead (`libraries/core/time/README.md`). A
  board platform with no `include/` names its images instead: ``Names: images
  `web_app_rpi_3b`, ...`` (`platforms/rpi-3b/README.md`).
- An opening of two to four sentences: what the library is for and what it is not.
- A short feature list, one line each, no file paths; then the API entry points.
- The `Untrusted input:` and `Footprint gate:` lines (one line each: the checker reads
  only that line), then, where a compliance matrix's
  `Scope:` line names the component, ``Compliance matrices
  (`research/protocols/compliance/`): `rfc768.md`, `rfc1122.md`.`` naming each such
  matrix (`libraries/net/udp/README.md`).

The second-level headings, and their order, are `HEADINGS` in
`tools/check-release/readme_checks.py` (checked by `check_release.py`, with the `Names:`
line and the matrix line; existing READMEs are ratcheted in
`tools/check-release/ratchet.json`). Any other topic is a `###` under the nearest of
them. What some of them hold:

- Files: one list item per header and source file saying what lives there, added in
  the commit that creates the file (the gate's release step refuses a missing one)
  (`` - `include/vtr/<name>/x.hpp`: ... ``); required once headers plus `src/` exceed
  three files.
- Limits and frames: every fixed limit, what allocates, coroutine frames per operation,
  measured where a test can check the count.
- Known hazards (`plan/rules.md`, "What implemented means" item 5): "None known" with the
  reason when there are none. A new hazard is also named, by its title, in the CHANGELOG.
- Verification: a summary of at most fifteen lines. Measured results and per-test
  evidence go in `tests/README.md`, mutation specs in `tests/mutations.json`.
- Benchmarks: the first numbers, with the machine and its load.

## USAGE.md

A component's usage guide (phase 12l has its shape and grading rubric) is its best
showcase, kept so as the code changes (`plan/rules.md`, "Usage stays the best showcase"):
a change to the component updates the guide and its examples in the same commit; a new
feature or a shorter way to do a task goes in when it makes the showcase better; every
code block is a tested example, and "Where it stands" keeps the grade true. When a change
to a public header leaves the guide as it is, its CHANGELOG entry says "Usage guide
unchanged: <why>" at the start of a line of its own (the release step reads only that,
and refuses a change with neither).

## What a README says

- What the component is now. History goes to the CHANGELOG; plans go to the phase file.
  Nor does history slip in as a denial ("no delay added", "not live"): a reader who never
  saw the earlier state would not have thought it (the owner, 2026-12-25).
- A decision is cited by number, without its status (`plan/rules.md`, "Library
  obligations").
- First benchmark numbers with the machine and its load, and the command that gives them,
  which runs from a checkout.

## CHANGELOG

An entry for each `project()` version; a new library starts at `0.1.0`, experimental.
Entries keep what was true at their release.
