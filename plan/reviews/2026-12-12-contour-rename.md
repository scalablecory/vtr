# Contour source/package rename: independent adversarial review

Index: ids none. Subject: The Contour source and package rename.

Date: 2026-12-12. Reviewed the staged rename against `9139d0e9`, together
with the working-tree follow-ups in `libraries/README.md`,
`tests/freestanding/link_probe.cpp` and `tools/tests/test_check_targets.py`.
The reviewer did not implement the rename. Brief: find what breaks the active
SmartVektor-to-Contour source/build/API migration while retaining its provenance.

## Findings

No confirmed or plausible rename defect remains in the reviewed working tree.
No status downgrade or additional implementation fix is requested by this review.
This conclusion covers the rename, not completion of the engine's separately
planned texture/dynamics work, hardware calibration or quiet-machine baselines.

## Scope and method

Read `CLAUDE.md`, `plan/rules.md`, and the `new-library` and
`adversarial-review` skills. Reviewed the complete staged diff, including all
renames/deletions and the additional working-tree changes identified above.

Read the new `libraries/media/contour` header, tests, benchmark, example, CMake,
README and CHANGELOG, and the `examples/contour-wav` implementation, simulated
I/O tests, fuzz entry point, configuration, CLI test, mutation recipe and docs.
The app's parser/rendering and CLI test were also compared over their complete
contents with the versions read during the preceding independent WAV review.
Read the rename map, current usage changes, registry/root CMake changes,
freestanding probe and tool-test update. For the large cross-library
`contour_model_test.cpp`, reviewed its complete rename diff and checked complete
file equivalence; its unchanged private model adapters were not re-audited.
Historical research and prior review reports were searched for classification,
not reread in full.

Read-only checks established:

- Sixteen source/configuration/CMake/recipe comparisons against `9139d0e9`
  match after replacing the former engine spelling with `contour`. C++
  comparisons additionally discard comments and whitespace. This includes the
  public preparation implementation, app parser/rendering, file driver,
  simulated tests, benchmark/example, unchanged CLI/fuzz/config files, both
  mutation recipes and the renamed cross-library model test. Arithmetic,
  constants, input validation, control mapping and file-processing behavior are
  unchanged; the new header comment adds provenance.
- Searches of active CMake, registry, library, example, test and tool code found
  no former runtime namespace, include path, package path or target identifier.
  The former library/app directories contain no files or tracked entries.
- `contour` occurs once in the portable component registry. Its public include,
  namespace, library dependency list, standalone project/version, example
  footprint selection and benchmark/test names agree. Root composition and
  freestanding callers select the new package. No compatibility alias keeps
  the former API active.
- All 36 entries in the two mutation specifications reference existing files,
  have exactly one matching source anchor, and name declared test targets.
  Existing filter substrings remain valid after test-prefix renaming.
- The Python integration test declares `build-target:contour_wav`; its CMake
  executable argument and target agree. The corrected helper-test expectation
  uses the actual sorted order `contour_wav`, `helper`, `wav_test`.
- Current usage links/commands and the library index use Contour. SmartVektor,
  DigiZoid ZO and Paul Berg remain explicitly attributed as inspiration. The
  hypothetical BOM, lack of measured hardware calibration, experimental status
  and outstanding performance baselines remain explicit. Historical branch,
  plan, research-generator and report names are intentionally retained and
  explained by `research/projects/smartvektor/contour-rename.md`.

## Validation boundary

No compiler, build, mutation, benchmark or source-edit operation was run by this
reviewer during this rename review; concurrent validation belonged to the
implementing session. That session reported the Contour component gate passed
three hosted profiles, 23 tidy translation units, four freestanding links,
dependency/release checks and standalone packaging, and reported six tool tests
passing. Those are supplied validation results, not independently rerun results.
The parent is running the renamed host application integrations separately.

The reviewer wrote only this report and did not stage or commit it. The parent
must include the reviewed working-tree follow-ups when committing the rename;
the earlier staged-only helper-test order predates its reported correction.
