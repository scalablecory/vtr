# Changelog: memcached

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- What a connection sends goes with `io::write`: it leaves at the end of the loop's turn,
  with what other connections wrote in it.
  Usage guide unchanged: its caller sees no difference.
- The test server writes with an `io::write_mode`.
  Usage guide unchanged: its caller sees no difference.
- Experimental: `memcached::cache` with `get`, `fill`, `find`, `remove` and
  `remove_surely` over one connection for each core; a server that is away is a miss
  (decision 0285, item 8), and what was removed is not filled in again with what was read
  before (decision 0288).
- A server that is given by its address costs no resolver: no socket and no memory for
  one.
Usage guide unchanged: a program sees no difference.
- Fixed: a server that answered all the time, each time late, lost its connection as
  silent when one answer was a second late, and so did one whose answers waited unread
  because the program had computed for that long.
Usage guide unchanged: it says of a late answer only that it is a miss.
- Fixed: a server that was asked for more than it could answer gave most answers too late,
  to nobody. `get` and `find` are now a miss at once while the oldest answer is late, and
  ask again when it has come; they sent on for a second more before. Fills and removals are
  sent as before. A program whose server is always further away than `within` finds nothing,
  as before, and gives a larger `within`.
- `vtr/memcached/wire.hpp`: the meta commands of memcached 1.6 without I/O.
- `vtr/memcached/testing/`: a made-up server, and `beside`, which runs a program next to
  it.
- Known hazards: "Nothing on the way is encrypted, and memcached asks nobody who they
  are", "A removal rests on its order", "After an outage old values can be there again",
  "What was read behind a `find` must not be filled in", "With the cache alone, a server
  that is away signs everybody out", "Another program's plain `set` ends the promise",
  "Texts look into their value".
