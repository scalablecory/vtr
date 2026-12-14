# README template

The sections and their order are `.claude/rules/readme.md`; the release check enforces
the fields in `tools/check-release/check_release.py`'s docstring and the `Names:` line,
the matrix line and the headings in `tools/check-release/readme_checks.py` (`HEADINGS`).
This is the skeleton to start from. `libraries/net/phy/README.md` is the nearest
finished one. Replace every `<...>`; delete a comment line in `( )` once followed. The
only second-level headings are the ones below, in this order; a topic section is a
`###` under the nearest.

The README says what the component is now. History goes to the CHANGELOG, plans to the
phase file, how it got there to the commit messages: no review ids, phases or dates.

````markdown
# <name>

Status: experimental (0.1.0). Decision <NNNN>.

Names: target `vtr::<name>`, include `<vtr/<dir>/...>`, namespace `vtr::<ns>`.
(Each must match the CMake target, the include directory and the namespace the headers
open; name the area when it could mislead, as `libraries/core/time/README.md` does.)

<Two to four sentences: what it is for, what it is built on, and what it is not.>

- <One feature per line, no file paths.>
- <...>

API: `vtr/<name>/<header>.hpp` (`<entry type>`, `<entry function>`), ...

```cpp
<five to ten lines a caller writes>
```

Example: `examples/<name>_example.cpp` (<what it shows>).

Standards: <RFC or datasheet, with its revision>.

Untrusted input: <what input, from whom>; fuzzed by `<name>_<input>_fuzz`.
Footprint gate: `<name>_footprint`.
Compliance matrices (`research/protocols/compliance/`): `<spec>.md`, `<spec>.md`.
(Required, naming each one, when a matrix's `Scope:` line names the component; see
`libraries/net/udp/README.md`.)

## Files
- `include/vtr/<name>/<x>.hpp`: <what lives there>.
- `include/vtr/<name>/detail/<y>.hpp`: <template bodies of ...>.
- `src/<z>.cpp`: <...>.
- `tests/<dev>_model.hpp`: <what it models; the fault switches>.

## Ownership, cancellation, allocation
(A driver may title it "Ownership, interrupts, allocation".)
<Who owns each buffer and for how long; what cancellation does and when the buffer is
free again; what allocates, from where.>

### Errors
<Decision 0096 item 14. Per public operation: the kinds it throws and the values it
returns instead; its guarantee after a throw (strong, basic, or broken: then only
`close()`); what is already done outside the object (bytes sent, blocks written); that
leases go back to their pools. The inputs that stay values, and why ("a peer chooses how
often"); the conversion boundaries. Until 13j's E8: the failure values, each with its
item 4 class.>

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
(Always the last heading.)
<First numbers, with the machine and its load, from `<name>_bench`.>
````
