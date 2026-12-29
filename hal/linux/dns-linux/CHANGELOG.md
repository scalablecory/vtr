# Changelog: dns-linux

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Questions have an EDNS record (`dns`), so an answer of up to 1,232 bytes comes in one
  packet. A server that drops such questions costs 2 s for each new name.
Usage guide unchanged: a lookup is written as before.
- `known_here`: what the hosts file says of a name, without a question to anybody.
  `dns::over_tls` asks it first.
Usage guide unchanged: a program looks names up with `resolve`.
- Many lookups at once share 12 sockets, lookups of one name share one question, and of a
  burst 64 questions leave at once and then one each 0.5 ms (`dns`, "Many lookups at
  once").
- Experimental: `dns::system_resolver` (decision 0248), names to addresses with this
  system's name servers and hosts file, with a usage guide (`USAGE.md`) and the programs
  `host` and `knock`, whose output is checked.
- A name without a dot is completed from the `search` or `domain` line, or one with fewer
  dots than `options ndots` says, and `system_result::full_name()` tells which name was
  found.
- Without IPv6 the sockets are IPv4 ones, and IPv6 servers are left out. The constructor
  threw there.
- A hosts file over 4 KiB has a table of its names. A lookup searched the whole text, 2.65
  ms on the loop's core for 100,000 lines. A new file is read, and its table made, in
  short steps while the lookups that need it wait.
- Moved to `dns`, under the same names: `files_error.hpp` and `system_files_stats`, which
  `dns-windows` has too.
- A name under a search domain that ends in `.local` is asked of the servers, so that the
  services of a Kubernetes cluster are found. It was refused with `local_name`.
- Known hazards (README): Whether there is IPv6 is found out once; A slow `/etc` stops the
  loop; An answer is not proof; A file that is written in place can be read half; A search
  domain that ends in `.local` is asked for, but not by its own name; Who writes the
  search domains hears of the names under them.
