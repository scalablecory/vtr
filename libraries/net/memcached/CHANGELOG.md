# Changelog: memcached

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `memcached::cache` with `get`, `fill`, `find`, `remove` and
  `remove_surely` over one connection for each core; a server that is away is a miss
  (decision 0285, item 8), and what was removed is not filled in again with what was read
  before (decision 0288).
- `vtr/memcached/wire.hpp`: the meta commands of memcached 1.6 without I/O.
- `vtr/memcached/testing/`: a made-up server, and `beside`, which runs a program next to
  it.
- Known hazards: "Nothing on the way is encrypted, and memcached asks nobody who they
  are", "A removal rests on its order", "After an outage old values can be there again",
  "What was read behind a `find` must not be filled in", "With the cache alone, a server
  that is away signs everybody out", "Another program's plain `set` ends the promise",
  "Texts look into their value".
