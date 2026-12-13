# 0034: Reference generators' third-party tools

- Status: accepted (decided by Claude under the owner's 2026-12-09 delegation)
- Date: 2026-12-09
- Phase: 8
- Governs: `tests/audio-model/`, `tools/reference/`

## Context
Accuracy tests compare against values computed at higher precision (CLAUDE.md, floating
point). Some come from `tests/reference.py` scripts that write committed tables: the
`color` generator imports mpmath; the `stability` generator uses only the standard
library (`fractions`, decision 0031). The 2026-12-09 review (L5.2) found these tools
unpinned and undocumented, so a table could not be regenerated to the same bytes, and
asked for allantools as well.

## Alternatives
- **Pin in a requirements file, install into a virtual environment** (chosen): one
  command, no change to the system Python, versions recorded beside the scripts.
- **Vendor the packages**: third-party code in the tree, against the from-scratch rule's
  spirit for no gain (they never reach the runtime).
- **Rewrite references with `fractions` only**: possible for rational definitions
  (stability), not for transcendental functions (color, fmath need arbitrary-precision
  sin, cbrt, atan2).
- **allantools as a cross-check of `stability`**: its estimators are double precision,
  the thing 0031's exact reference replaces; where it and SP 1065 differ the record
  already follows the publication. Not needed by any generator, so not pinned.

## Decision
`tools/reference/requirements.txt` pins what generators import (mpmath 1.2.1, the
version the committed tables were made with). `tools/reference/setup.sh` makes a virtual
environment (`~/.cache/vtr/reference-venv`); `tools/reference/python` runs a generator in
it, or in the system Python after checking the pinned versions. These are development
tools: no build, test or image imports them at run time; generated tables are committed.
A new generator dependency is added to the requirements file in the same commit as the
generator.

## Consequences
Regenerating a table is reproducible on another machine. Adding allantools later needs
only a line here and a reason. The system Python on the development machine (Ubuntu's
python3-mpmath) reports no package version; the wrapper reads the module's own.

## Evidence
2026-12-09: `tools/reference/python` with the system mpmath 1.2.1 and `setup.sh` into a
fresh environment both work; `grep import` over `tests/reference.py` files: only mpmath.

## Audio artifact tools (2026-12-12)

The owner authorized the Contour artifact investigation. Its offline analyzer
uses NumPy 1.26.4 (DFT), SciPy 1.11.4 (independent filtering/reconstruction), and
Matplotlib 3.6.3 (saved plots), pinned in `tools/audio-artifacts/requirements.txt`.
Calibration tests verify amplitude/window normalization, known harmonics/folding,
clipping and interpolation convergence. These are independent development tools;
portable runtime DSP remains from scratch. Alternatives were a second in-tree
FFT/filter implementation (less independence) or external GUI measurements
(harder to reproduce and minimize). Generated signals, not recorded music, are used.
