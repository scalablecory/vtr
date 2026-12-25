# dns-linux

Status: experimental (0.1.0). Decision 0248.

Names: target `vtr::dns-linux`, include `<vtr/dns/system_resolver.hpp>`, namespace
`vtr::dns`: the Linux part of `dns`.

Names to addresses as this Linux system sees them: `dns`'s resolver with io_uring's
sockets, the system's name servers and its hosts file, as one object. It is not the C
library's `getaddrinfo`: it reads the two files and nothing else of the system's settings.
Kept out of `dns` so that portable library stays free of OS headers.

- Asks the servers of `/etc/resolv.conf`, over UDP and, for an answer that is cut short,
  over TCP. A server that is dead is asked last for five minutes.
- Knows the names of `/etc/hosts`, and `localhost`. Names under `.local`, `.invalid` and
  `.onion` go to no server.
- Sees within a second that one of the files is another, and `reload` reads them at once.

API: `vtr/dns/system_resolver.hpp` (`system_resolver`, `system_files`,
`system_files_stats`), `vtr/dns/files_error.hpp` (`files_error`). The outcomes are `dns`'s
(`result`, `status`, `family`), and `dns::connector` takes the object as its resolver.
[USAGE.md](USAGE.md) shows it in use.

Untrusted input: none (the files are the system's own; their readers and the parser of the servers' answers are `dns`'s, fuzzed there)
Footprint gate: `dns-linux_footprint`

## Files

- `include/vtr/dns/system_resolver.hpp`: the object.
- `include/vtr/dns/files_error.hpp`: what keeps it from being made.
- `src/system_resolver.cpp`: the files, and a lookup's way through what it knows.

## Ownership, cancellation, allocation

The object owns its sockets, its buffers and the text of both files, on the heap. The ring
and the loop must outlive it, and it must outlive its lookups, which it counts: its
destructor asserts that none is under way. It belongs to the thread of its loop. A lookup
copies its name at the call. A canceled token ends it with `canceled`, a limit with
`timed_out`.

A lookup looks at the time, size and number of the two files when the last look is a
second old or more, and reads one that is another. That is two `stat` calls, and it blocks
the loop for them and for a read. The same servers in a new file change nothing; others
empty the memory of answers. A file that is gone or cannot be read at such a look leaves
the old answers, counted in `files_stats().failed`: an editor may be about to put it back.
`reload` takes a file that is gone for an empty one.

### Errors

How a lookup ended is a value, `result::code`. What is thrown:

- The constructor and `reload`: `io_failure` (`servers_unreadable`, `hosts_unreadable`)
  for a file that is there and cannot be read, `out_of_space` (`too_large`),
  `std::bad_alloc`. After a throw from `reload` the old answers stay. The constructor also
  throws `io_failure` (`no_chance`) for a source of chance that gives nothing, and what
  `uring` throws when no IPv6 socket can be opened.
- `resolve`: `out_of_space` for a coroutine frame, and `std::bad_alloc` when there is a
  new hosts file and no memory for it.

## Limits and frames

- 3 servers, 4 addresses of a name and 8 remembered answers, as `dns` has them. Without a
  `nameserver` line the server is 127.0.0.1 (resolv.conf(5)).
- Each file up to `system_resolver::max_file`, 8 MiB. The hosts file is searched from its
  start for each lookup.
- The object is 3728 bytes on x86-64 (`dns_linux_test` holds it), and has buffers of 4096
  bytes, one for each lookup that waits for a server. An answer over TCP has to fit into
  one.
- Frames of a lookup that waits for a server, x86-64, by `tools/frames/frames.py`: 3.5
  kilobytes in four with GCC 14 (debug), 3.2 in one with Clang 20 (optimized). They come
  from the default pool.

## Known hazards

- **It needs a kernel with IPv6.** Its sockets are IPv6 ones, which reach IPv4 servers
  too. Where they cannot be opened the constructor throws.
- **A slow `/etc` stops the loop.** The files are read with blocking calls. It matters
  when they are on a network drive or large.
- **An answer is not proof**, as for `dns`: let TLS tell who is there.
- **A file that is written in place can be read half.** The next look, a second later,
  sees that it has changed again and reads the rest. A program that writes a new file and
  renames it has no such moment.

## Not supported

- `search` and `domain` lines, so a bare `printer` is asked for as it is, and the
  `options` of resolv.conf.
- `/etc/nsswitch.conf` and what it names: LDAP, mDNS, a container's own names.
- A server with a link-local IPv6 address (`fe80::1%eth0`), which is skipped.
- What `dns` does not support: DNSSEC, EDNS, and records other than addresses.

## Verification

- `dns_linux_test` (16 cases), in a network namespace of its own with two scripted servers
  on kernel sockets: which source answers which name; files that change, vanish, cannot be
  read or are too long; a dead first server; the limit and the token; TCP;
  `dns::connector`; an object that goes before its lookup.
- `host_runs`: the guide's program, with a hosts file, and with a dead first server.
- `knock_runs`: a connect to a name of the hosts file, and to one of the server's.
- Mutations: `tests/mutations.json`.
- **Not tested**: a kernel without IPv6, and a read that a signal interrupts.

## Benchmarks

`dns_linux_bench`: a name searched in a hosts file of 13 lines and in one of 100,000, and
a lookup that the hosts file answers. No numbers yet: they need a quiet machine.
