# Changelog: dns-windows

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
- A name server that somebody sets is asked within a second, not ten: `iphelper` watches
  the servers and suffixes. Where Windows refuses that watch or ends it, it takes up to
  ten as before, and `watching()` says so.
- Experimental: `dns::system_resolver` for Windows (decision 0248), names to addresses
  with the servers and suffixes of the network adapters and the hosts file, with a usage
  guide (`USAGE.md`) and the programs `dns_windows_host` and `dns_windows_knock`, whose
  output is checked.
- A hosts file over 4 KiB has a table of its names, made in short steps. A lookup searched
  the whole text, which held the loop for milliseconds with 100,000 lines.
- A name under a suffix that ends in `.local`, as a company's `corp.local`, is asked of
  the servers. It was refused with `local_name`.
- Known hazards (README): Questions go out as they are; It does not know the rules for
  single domains; A look at the system stops the loop; An answer is not proof; A suffix
  that ends in `.local` is asked for, but not by its own name; Who gives the suffixes
  hears of the names under them.
