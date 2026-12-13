# Exemplars: one component to copy per kind

Copy the exemplar's shape, not a neighbour's: an agent generalizes from what it reads
nearby, and the tree holds several variants of most jobs. Each exemplar passes every
release check: `tools/check-release/check_release.py` fails when one named in the table
below has an entry in `tools/check-release/ratchet.json` (the `exemplars` check), so a
component is listed here only once it conforms. Where an exemplar disagrees with
`conventions.md`, the rule files or the release check, those win.

| Kind | Exemplar | Copy from it |
|---|---|---|
| Small device driver with a register model | `hal/ti` | header comment with datasheet revision and operation order (`tmp117.hpp`); a `valid()` on the config, checked before the bus; one `tests/<dev>_model.hpp` per part; behaviour-named test cases; the fuzz target over the bus; `tests/mutations.json` |
| Protocol with timers | `libraries/net/ntp` | the sans-I/O core taking time as an argument (`engine.hpp`) and the coroutine driver around it (`client.hpp`); each config's `valid()` and where it is refused |
| Header-only template with split bodies | `libraries/net/http` | `server.hpp` holds declarations and contracts, `detail/` the bodies; one corpus directory per fuzz target |
| Compiled library with split sources | `libraries/net/http2` | `src/connection_*.cpp` by concern; `tests/mutations.json` |
| Numerical library | `libraries/time/servo` | accuracy stated as measured; the example (`examples/steer.cpp`); `two_dac_config`'s `valid()` and its `invalid_config` status |
| Board composition shared with its twin | `platforms/rpi-3b` with `examples/web-app/rpi_app.hpp` | one `composition` class used by the image and the simulated twin; a `Names: images ...` line. The steps are the `add-board` skill's |
| README | `libraries/net/phy/README.md` | the section order; start from `readme-template.md` |

The `exemplars` check reads the backticked `libraries/...`, `hal/...` and `platforms/...`
paths in the Exemplar column and maps each to the component whose directory holds it.
