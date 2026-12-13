# Contour naming and source migration

2026-12-11. The owner chose **Contour** for the evolving audio enhancement engine.
The initial default is inspired by Paul Berg's DigiZoid SmartVektor patents and
the ZO product line; that inspiration does not define the engine's future scope.
This change renames the active code without changing its DSP or config semantics.

| Former identity | Current identity |
| --- | --- |
| `libraries/media/smartvektor` | `libraries/media/contour` |
| `<vtr/smartvektor/model.hpp>` | `<vtr/contour/model.hpp>` |
| CMake `vtr::smartvektor`, namespace `vtr::smartvektor` | CMake `vtr::contour`, namespace `vtr::contour` |
| `smartvektor_test`, `smartvektor_example`, `smartvektor_bench` | `contour_test`, `contour_example`, `contour_bench` |
| `examples/smartvektor-wav` | `examples/contour-wav` |
| `smartvektor_wav`, `smartvektor_wav_sim`, `smartvektor_wav_cli` | `contour_wav`, `contour_wav_sim`, `contour_wav_cli` |
| `smartvektor_config_fuzz` and its replay | `contour_config_fuzz` and its replay |
| `tests/audio-model/smartvektor_model_test.cpp`, `smartvektor_model_test` | `tests/audio-model/contour_model_test.cpp`, `contour_model_test` |

Includes, callers, freestanding probes, build registry, footprint names, mutation
recipes, test prerequisites and current usage documentation move together. No
compatibility namespace or target alias retains the old engine name. The package
remains experimental 0.1.0; this is a source/build-name migration.

The branch and owning plan keep their historical `smartvektor-patents` key.
Patent studies, reference-generator paths, original self-review quotations and
historical review findings remain under their existing names. Older reports'
commands refer to the revisions they reviewed; use the mapping above for current
tests. The current [file-app report](wav-example.md) uses the new commands.

```sh
python3 tools/check.py build contour_wav
build/linux-gcc/vtr/contour-wav/contour_wav input.wav output.wav examples/contour-wav/default.conf
```

Validation, 2026-12-12: full `contour` gate passes GCC/Clang/ASan, 23 tidy
translation units, four freestanding link targets, dependency/release checks and
standalone packaging/tests. The targeted integration suite passes all 56 native
cases, independent WAV CLI and three fuzz replays under each hosted profile.
Six tooling regressions and all 36 mutation-anchor checks pass. The
[independent review](../../../plan/reviews/2026-12-12-contour-rename.md) finds no
remaining rename defect and verifies source/config equivalence. DSP behavior,
text configuration, sample conversion and caller-owned streaming storage remain
unchanged. No new fuzz campaign, mutation execution or timing comparison is
claimed for this mechanical rename.

The first ASan integration driver was stopped during an unrelated whole-tree
build: CTest omitted commands for two unbuilt renamed native executables. The
explicit-target build followed by the complete targeted ASan run is the
authoritative result. Build fresh native targets once before test discovery.

Prior quiet-machine performance baseline and calibration gaps remain open; this
rename makes no new sound-quality, performance or hardware-fidelity claim.
