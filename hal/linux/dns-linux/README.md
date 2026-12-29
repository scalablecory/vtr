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
- Completes a name without a dot from the file's `search` or `domain` line, or one with
  fewer dots than its `options ndots` says, and tells which name was found.
- Knows the names of `/etc/hosts`, and `localhost`. Names under `.local`, `.invalid` and
  `.onion` go to no server, but for those under a search domain of the file that ends in
  `.local`, as a Kubernetes cluster's.
- Sees within a second that one of the files is another, and `reload` reads them at once.
- Works without IPv6 too, with IPv4 sockets.

API: `vtr/dns/system_resolver.hpp` (`system_resolver`, `system_files`). What it shares
with `dns-windows`, which has the same object for Windows, is in `dns`: `system_result`,
`system_files_stats` and the calls (`vtr/dns/searching_resolver.hpp`), and `files_error`.
`dns::connector` takes the object as its resolver. [USAGE.md](USAGE.md) shows it in use.

Untrusted input: none (the files are the system's own; their readers and the parser of the servers' answers are `dns`'s, fuzzed there)
Footprint gate: `dns-linux_footprint`

## Files

- `include/vtr/dns/system_resolver.hpp`: the object.
- `src/system_resolver.cpp`: the two files, when they are read and kept.
- `tests/lab.hpp`: two scripted servers in a network namespace, for the tests.

## Ownership, cancellation, allocation

The object owns its sockets, its buffers and the text of both files, on the heap. The ring
and the loop must outlive it, and it must outlive its lookups, which it counts: its
destructor asserts that none is under way. It belongs to the thread of its loop. A lookup
copies its name at the call. A canceled token ends it with `canceled`, a limit with
`timed_out`.

A lookup looks at the time, size and number of the two files when the last look is a
second old or more, and reads one that is another. That is two `stat` calls, and it blocks
the loop for them and for each read of 16 KiB. The same servers in a new file change
nothing; others empty the memory of answers.

A hosts file over 4 KiB has a table of its names, so that a lookup costs the same however
long it is (`dns`'s `hosts_table`): 16 bytes for each name, 1.6 MB for 100,000. The
lookups that find the file new, and the first ones after the object is made or reloaded,
wait until it is read and its table made: 20 ms for 100,000 lines, in some thousand steps
of a few ten microseconds with the loop's other work between them. One of the waiting
lookups does the steps; when it is canceled, another goes on, or the next. Old and new
table are in memory together for that time. A shorter file is searched from its start and
has no table, and the object holds one pointer for what it does without.

A file that is gone or cannot be read at such a look leaves the old answers, counted in
`files_stats().failed`: an editor may be about to put it back. So does a hosts file whose
text there is no memory for. When there is none for the table alone, each lookup searches
the text whole, 2.65 ms for 100,000 lines, after it has tried again to go on with the
table. `reload` takes a file that is gone for an empty one.

### Errors

How a lookup ended is a value, `result::code`. What is thrown:

- The constructor and `reload`: `io_failure` (`servers_unreadable`, `hosts_unreadable`)
  for a file that is there and cannot be read, `out_of_space` (`too_large`),
  `std::bad_alloc`. After a throw from `reload` the old answers stay. The constructor also
  throws `io_failure` (`no_chance`) for a source of chance that gives nothing, and what
  `uring` throws when neither an IPv6 nor an IPv4 socket can be opened. Where the machine
  is only short of descriptors or memory, that is not taken for a lack of IPv6.
- `resolve`: `out_of_space` for a coroutine frame, and `std::bad_alloc` when the servers'
  file is new and there is no memory for its text.

## Limits and frames

- 3 servers, 6 search domains, 4 addresses of a name and 8 remembered answers, as `dns`
  has them. Without a `nameserver` line the server is 127.0.0.1 (resolv.conf(5)). The last
  `search` or `domain` line counts.
- `ndots` is 1 without the option, and 15 at most. Under `ndots:0`, which Docker writes, a
  name without a dot is asked for as it is first, and then with the search domains.
- A name that is completed is a question for each search domain that does not have it.
  Only "there is no such name" leads on to the next: a failure ends the search, and so
  does a name without an address of the kind asked for, so that the two addresses of
  `printer` are of one machine.
- Each file up to `system_resolver::max_file`, 8 MiB.
- The object is 5384 bytes on x86-64 (`dns_linux_test` holds it), and has buffers of 4096
  bytes, one for each lookup that waits for a server. An answer over TCP has to fit into
  one.
- Frames of a lookup that waits for a server, x86-64, by `tools/frames/frames.py`: 5,016
  bytes in four with GCC 14 (debug), 4,656 in two with Clang 20 (optimized). They come
  from the default pool.

## Known hazards

- **Whether there is IPv6 is found out once,** when the object is made. Where IPv6 comes
  later, a program that wants its servers makes a new one.
- **A slow `/etc` stops the loop.** The files are read with blocking calls. It matters
  when they are on a network drive. The constructor and `reload` read a long hosts file in
  one go, 2 ms for 100,000 lines in memory.
- **An answer is not proof**, as for `dns`: let TLS tell who is there.
- **A file that is written in place can be read half.** The next look, a second later,
  sees that it has changed again and reads the rest. A program that writes a new file and
  renames it has no such moment.

- **A search domain that ends in `.local` is asked for, but not by its own name.** With
  `corp.local` in the file `files.corp.local` goes to the servers, and `corp.local` is
  refused, as a computer of the local network may have that name. A search domain `local`
  lets no name through. Whoever needs such a name asks a `dns::resolver`.
- **Who writes the search domains hears of the names under them,** under `.local` too, and
  can answer. That may be a stranger's network, where a DHCP client writes the file.

## Not supported

- The other `options` of resolv.conf. The variables `LOCALDOMAIN` and `RES_OPTIONS`, and a
  search domain from the machine's own name where the file has none.
- A name with `ndots` dots or more is not completed after its own question found nothing,
  as glibc does: that sends whole names to other servers (RFC 1535).
- Names of the local network's computers under `.local`: `mdns` asks for them. Those under
  a search domain are asked of the servers alone, where RFC 6762 3 wants multicast.
- `/etc/nsswitch.conf` and what it names: LDAP, mDNS, a container's own names.
- A server with a link-local IPv6 address (`fe80::1%eth0`), which is skipped.
- What `dns` does not support: DNSSEC, and records other than addresses.

## Verification

- `dns_linux_test` (21 cases), in a network namespace of its own with two scripted servers
  on kernel sockets: which source answers which name; files that change, vanish, cannot be
  read or are too long; a long hosts file taken in steps, and without memory; a dead first
  server; the limit and the token; TCP; `dns::connector`; an object that goes before its
  lookup.
- `dns_linux_dropped_test` (1 case), in the same network: the task of a lookup that reads
  a port for others is destroyed as their answers come, and all are found.
- `dns_linux_search_test` (17 cases), in the same network: which names the servers are
  asked for, those under `.local` too, in which order, and what ends the search.
- `dns_linux_family_test` (7 cases): a process whose kernel refuses IPv6 sockets (a
  seccomp filter), a network with IPv6 switched off, neither family, and the sockets of
  either.
- `host_runs`: the guide's program, with a hosts file, with the settings of a container in
  Kubernetes, and with a dead first server.
- `knock_runs`: a connect to a name of the hosts file, and to one of the server's. Both
  are skipped where io_uring is refused, as under qemu-user.
- `dns_linux_dnsmasq`: `host` against dnsmasq in a network namespace. 50 addresses of a
  name come in one packet, 120 over TCP.
- Mutations: `tests/mutations.json`.
- **Not tested**: a real Kubernetes cluster, a kernel built without IPv6 (the filter stands
  for one), and a read that a signal interrupts.

## Benchmarks

`dns_linux_bench`, 2026-12-25, AMD Ryzen 9 5950X (32 hardware threads, not pinned) under
WSL2, clang 20 optimized (linux-clang), fastest of 5 runs under the measurement lock at a
1-minute load average of 0.99 to 1.00.

| Benchmark | Time |
|---|---|
| resolve a name of a short hosts file | 433 ns |
| resolve a name of a hosts file of 100,000 lines | 210 ns |
| read a hosts file of 100,000 lines and make its table | 18.1 ms |
| one step of making that table, the mean | 22.4 us |

The search from the start that the table stands in for took 2.65 ms for each name.
