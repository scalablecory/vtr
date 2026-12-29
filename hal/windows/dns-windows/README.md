# dns-windows

Status: experimental (0.1.0). Windows only. Decision 0248.

Names: target `vtr::dns-windows`, include `<vtr/dns/system_resolver.hpp>`, namespace
`vtr::dns`: the Windows part of `dns`.

Names to addresses as this Windows system sees them: `dns`'s resolver with `iocp`'s
sockets, the name servers and suffixes of the network adapters, and the hosts file, as one
object. It is not Windows' own lookup (`getaddrinfo`, `DnsQueryEx`): it asks the servers
itself, and Windows' DNS service has no part in it. `dns-linux` has the same object for
Linux.

- Asks the servers of the adapters that are up, over UDP and, for an answer that is cut
  short, over TCP. A server that is dead is asked last for five minutes.
- Completes a name without a dot with the system's suffixes, and says which name was
  found.
- Knows the names of the hosts file, and `localhost`. Names under `.local`, `.invalid` and
  `.onion` go to no server, but for those under a suffix of the system that ends in
  `.local`, as a company's.
- Sees another network and another hosts file by itself, and `reload` asks at once.

API: `vtr/dns/system_resolver.hpp` (`system_resolver`, `system_files`). What the two
systems share is in `dns`: `system_result`, `system_files_stats` and the calls
(`vtr/dns/searching_resolver.hpp`), and `files_error`. `dns::connector` takes the object
as its resolver. [USAGE.md](USAGE.md) shows it in use.

Untrusted input: none (the settings are the system's own; the readers of the hosts file and of the servers' answers are `dns`'s, fuzzed there)
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/dns/system_resolver.hpp`: the object.
- `src/system_resolver.cpp`: the settings and the hosts file, when they are read and kept.

## Ownership, cancellation, allocation

The object owns its sockets, its buffers and the hosts file's text, on the heap. The port
and the loop must outlive it, and it must outlive its lookups, which it counts: its
destructor asserts that none is under way. It belongs to the thread of its loop. A lookup
copies its name at the call. A canceled token ends it with `canceled`, a limit with
`timed_out`.

A lookup looks at the hosts file's times and size when the last look is a second old or
more, and reads a file that is another. At the same look it asks Windows for the servers
and suffixes, if Windows has said since that an address, an adapter, a route, a server or
a suffix may have changed (`iphelper::change_watch` and `iphelper::name_settings_watch`,
whose calls come on Windows' threads and set one flag), or if the last question is ten
seconds old, for what neither has seen. When Windows refuses the second of them, or ends
it later, the ten seconds are all there is, and `watching()` is false. The same servers
change nothing; others empty the memory of answers. A question that Windows refuses, and a
file that is gone or cannot be read, leave the old answers, counted in
`files_stats().failed`. `reload` takes a file that is gone for an empty one.

A hosts file over 4 KiB has a table of its names, as in
[`dns-linux`](../../linux/dns-linux/README.md#ownership-cancellation-allocation): 16 bytes
for each name. The lookups that find the file new, and the first ones after the object is
made or reloaded, wait until it is read and its table made, in short steps with the loop's
other work between them. The file is open for that time, shared for others to read, write,
delete and rename. Without memory for the text the old names stay, counted in
`files_stats().failed`; without memory for the table alone each lookup searches the text
whole, after it has tried again to go on with the table.

### Errors

How a lookup ended is a value, `result::code`. What is thrown:

- The constructor and `reload`: `io_failure` (`hosts_unreadable`) for a hosts file that is
  there and cannot be read, `out_of_space` (`too_large`), what
  `iphelper::read_name_settings` throws, `std::bad_alloc`. After a throw from `reload` the
  old answers stay. The constructor also throws `io_failure` (`no_chance`) for a source of
  chance that gives nothing, what `iphelper::change_watch` throws, and what `iocp` throws
  when neither an IPv6 nor an IPv4 socket can be opened.
- `resolve`: `out_of_space` for a coroutine frame, and `std::bad_alloc` when it asks the
  system again and there is no memory.

## Limits and frames

- 3 servers, 6 suffixes, 4 addresses of a name and 8 remembered answers, as `dns` has
  them. With several adapters up, the one with the lowest metric comes first, with its
  servers and with its suffixes (`iphelper`).
- The hosts file up to `system_resolver::max_file`, 8 MiB.
- The object is 5512 bytes on x86-64 (`dns_windows_test` holds it), and has buffers of
  4096 bytes, one for each lookup that waits for a server. An answer over TCP has to fit
  into one. The frames are those of `dns-linux`, from the default pool; they were not
  measured on Windows.

## Known hazards

- **Questions go out as they are,** in plain text, also where Windows is set to encrypt
  its own (DNS over HTTPS). [dns-over-tls](../../../libraries/net/dns-over-tls/README.md)
  asks in private, servers that the program names.
- **It does not know the rules for single domains** that a VPN or a company gives Windows
  (the Name Resolution Policy Table). Such a name is asked of the usual servers, which may
  not know it, and which then have heard of it.
- **A look at the system stops the loop** for a few milliseconds, every ten seconds
  while names are looked up and after each change that Windows tells of, at most once a
  second. It is `iphelper`'s "A read holds up its thread for
  milliseconds".
- **An answer is not proof**, as for `dns`: let TLS tell who is there.
- **A suffix that ends in `.local` is asked for, but not by its own name.** With the
  suffix `corp.local` `files.corp.local` goes to the servers, and `corp.local` is refused,
  as a computer of the local network may have that name. A suffix `local` lets no name
  through. Whoever needs such a name asks a `dns::resolver`.
- **Who gives the suffixes hears of the names under them,** under `.local` too, and can
  answer. That may be a stranger's network, by DHCP.

## Not supported

- Windows' memory of answers, and names on the local network without a server (LLMNR,
  NetBIOS, mDNS).
- Asking by multicast for a name under a suffix that ends in `.local`, as RFC 6762 3
  wants: the servers alone are asked.
- A hosts file that was moved with the registry's `DataBasePath`.
- What `iphelper` leaves out: servers with a link-local IPv6 address, and the parents of
  the machine's domain as suffixes.
- What `dns` does not support: DNSSEC, and records other than addresses.

## Verification

- `dns_windows_test` (21 cases), on Windows (decision 0210 item 5), in the `windows-clang`
  preset, with settings and a hosts file of its own and two scripted servers on kernel
  sockets of the loopback: which source answers which name; suffixes, also those that end
  in `.local`; settings that change or are refused, with a watch that Windows grants,
  refuses or ends; a hosts file that changes, vanishes, is locked, long or too long, or
  has no memory; TCP; `dns::connector`; IPv4 sockets where no IPv6 one opens. And once
  with the system's own settings, without a question to a server.
- `dns_windows_host_runs`, `dns_windows_knock_runs`: the guide's programs, with names that
  need no server.
- By hand on one PC, 2026-12-24: names of the Internet were found with its own servers, of
  which the first, an IPv6 one, is dead. Two lookups took two seconds each, and the next 3
  ms. Windows' own `Resolve-DnsName` got no answer from that server either.
- The search order and the machine without IPv6 are `dns`'s code, tested in `dns-linux`.
- Mutations: `tests/mutations.json`.
- **Not tested**: a real change of network or of a server, since the tests alter no
  setting and make it up, and a Windows whose IPv6 is off.

## Benchmarks

`dns_windows_bench`, 2026-12-25, AMD Ryzen 9 5950X (32 hardware threads, not pinned),
Windows 11 with WSL2 on, clang 20 optimized (windows-clang), fastest of 5 runs under the
measurement lock at a 1-minute load average of 0.90 to 0.97 in WSL (Windows' own load is
not seen there).

| Benchmark | Time |
|---|---|
| resolve `localhost` | 139 ns |
| ask Windows for the servers and suffixes | 1.89 ms |
