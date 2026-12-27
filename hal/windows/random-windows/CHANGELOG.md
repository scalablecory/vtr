# Changelog: random-windows

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- The guide's program makes its generator with `random::generator::from`, which throws when
  Windows refuses. The guide's grade is shippable.
- `random::system_source` in `vtr/random/system.hpp`: the name that this source shares with
  `random-linux` (decision 0242).
- `bcrypt_source::fill` is `[[nodiscard]]`: after a dropped `false` the buffer is not
  random.
  Usage guide unchanged: its programs look at the answer.
- Experimental: `bcrypt_source`, the entropy source on Windows.
- A usage guide (`USAGE.md`), with an example whose output is checked.
- Known hazards (README): A failure is only a `false`.
