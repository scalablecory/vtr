# README template

The sections and their order are `.claude/rules/readme.md`; the fields the release
check enforces are in `tools/check-release/check_release.py`'s docstring. This is the
skeleton to start from. `libraries/net/phy/README.md` is the nearest finished one (it
has no `Names:` line yet). Replace every `<...>`; delete a comment line in `( )` once
followed.

The README says what the component is now. History goes to the CHANGELOG, plans to the
phase file, how it got there to the commit messages: no review ids, phases or dates.

````markdown
# <name>

Status: experimental (0.1.0). Decision <NNNN>.

Names: target `vtr::<name>`, include `<vtr/<name>/...>`, namespace `vtr::<ns>`.
(Say so when any of them differs from the directory name, and name the area when the
area could mislead, as `libraries/core/time/README.md` does.)

<Two to four sentences: what it is for, what it is built on, and what it is not.>

- <One feature per line, no file paths.>
- <...>

API: `vtr/<name>/<header>.hpp` (`<entry type>`, `<entry function>`), ...

```cpp
<five to ten lines a caller writes>
```

Example: `examples/<name>_example.cpp` (<what it shows>).

Standards: <RFC or datasheet, with its revision>. Requirement matrix:
`research/protocols/compliance/<spec>.md`.
(Only for a component that implements a standard or a datasheet; every matrix that
cites the component is named here.)

Untrusted input: <what input, from whom>; fuzzed by `<name>_<input>_fuzz`.
Footprint gate: `<name>_footprint`.

## Files
- `include/vtr/<name>/<x>.hpp`: <what lives there>.
- `include/vtr/<name>/detail/<y>.hpp`: <template bodies of ...>.
- `src/<z>.cpp`: <...>.
- `tests/<dev>_model.hpp`: <what it models; the fault switches>.

## Ownership, cancellation, allocation
<Who owns each buffer and for how long; what cancellation does and when the buffer is
free again; what allocates, from where.>

## Limits and frames
<Every fixed limit and who shares it; coroutine frames per operation, with the test that
counts them.>

## Known hazards
<Each hazard a caller can meet, or "None known", with the reason.>

## Not supported
<Each boundary, and what happens when a caller crosses it (the error, the test).>

## Verification
<At most fifteen lines: which tests cover which behaviour, the contract suites passed,
the fuzz targets, the QEMU runs. The mutation specs are in `tests/mutations.json`;
measured results and per-test evidence go in `tests/README.md`.>

## Benchmarks
<First numbers, with the machine and its load, from `<name>_bench`.>
````
