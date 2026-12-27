# iphelper

Status: experimental (0.1.0). Windows only.

Names: target `vtr::iphelper`, include `<vtr/iphelper/network.hpp>`, namespace
`vtr::iphelper`.

What a server asks Windows about its network, through the IP Helper API: the name servers
for a resolver, the interface and addresses for a responder such as `mdns`, and a call
when they may have changed. On Linux a host reads the same from `/etc/resolv.conf`,
`/proc/net`, `getifaddrs(3)` and rtnetlink. It changes no setting and sends nothing.

- `name_servers`: the resolvers of the interfaces that are up, in the order of their
  metrics.
- `read_name_settings`: the same servers, and the suffixes that a short name is completed
  with.
- `default_interface`, `default_interface6`, `find_interface`: the interface by which IPv4
  or IPv6 packets to the Internet leave, a VPN's included, or the one a user named.
- `read_interface`: whether it runs, its first IPv4 address and mask, its IPv6 addresses.
- `change_watch`: rings a bell, such as an `iocp::doorbell`, or calls a function when an
  address, an interface or a route may have changed.
- `name_settings_watch`: the same when a name server or a suffix may have changed.

API: `vtr/iphelper/network.hpp`. [USAGE.md](USAGE.md) shows it in use.

Untrusted input: none
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/iphelper/network.hpp`: all of the above.
- `src/network.cpp`: the questions to Windows, and the watches.
- `include/vtr/iphelper/detail/system.hpp`: Windows' functions for `name_settings_watch`,
  which tests replace.
- `include/vtr/iphelper/testing/made_up_registry.hpp`: a registry for tests, whose changes
  and refusals are made up.
- `src/select.hpp`: what is taken from its answers, apart so that tests can make up
  answers.

## Ownership, cancellation, allocation

The reads return values, may be made on any thread, and allocate the list Windows fills
(about 16 KiB) for as long as they run.

`change_watch` allocates nothing of its own and cannot be moved, since Windows holds its
address. Its bell, or its function and context, must live as long as it. The function runs
on threads of Windows' and must only wake another one, as `iocp::doorbell::ring` does;
destroying the watch waits for calls under way.

`name_settings_watch` is the same in all of this. It has a handle to three keys of the
registry with the right to be notified and no other, an event for each, and a wait of
Windows' thread pool. A key that does not exist is left out, and `lost()` says when one is
watched no more.

### Errors

`name_servers`, `read_name_settings`, `read_interface` and the two for the default
interface throw `io_failure` when Windows refuses the question and `out_of_space` when it
has no memory for it, the first three also `std::bad_alloc`; nothing is left behind. The
constructors of the watches throw the first two, and watch nothing then. "None" is a
value: a count of 0, an index of 0. `find_interface` throws nothing.

## Limits and frames

No coroutines, no frames. A list that grows during eight attempts to read it is an
`io_failure`. A read takes 1.5 to 2 ms ("Benchmarks"), and took up to 7 in a probe on a
machine with six interfaces, during which the calling thread does nothing else.

## Known hazards

- **Destroying a watch inside its own call never ends.** Windows waits for the call that
  is waiting.
- **A read holds up its thread for milliseconds.** On a server's loop, read at start and
  after a change only.
- **Under a VPN that takes all traffic, the default interface is the VPN's.** A responder
  that serves the neighbours on the local network, `mdns` for one, then needs the other
  interface: let the user name it, and take `find_interface`.

## Not supported

The interface for an address you give: ask Windows' `GetBestInterfaceEx`. Word of a first
policy for names, on a machine that had none, while a watch runs. The name servers of one
interface, those a policy gives for one domain, and link-local ones. The parents of the
machine's own domain as suffixes, which Windows can also try ("devolution"). Setting
anything.

## Verification

`iphelper_test` (25 cases), on Windows (decision 0210 item 5), in the `windows-clang`
preset. Over lists made up by the test: the order, duplicates and limits of the name
servers, the order of the suffixes and a list for the whole machine, the servers that
Windows makes up, addresses under duplicate detection, and the default interface with a
VPN's half routes (IPv4 and IPv6), without them, and beside routes to one host. Over the
machine's own: the loopback interface, the default interfaces against
`GetBestInterfaceEx`, the name servers against `GetNetworkParams`. The IPv4 ones are
skipped without a network. Mutations: `tests/mutations.json`.

`iphelper_names_test` (8 cases): `name_settings_watch` with Windows' two functions
replaced: a ring for each change of each key, the question asked again before the ring, a
key that is missing, refused or removed, and the end with calls under way. Over the
machine's own registry: that it can be watched and every handle is closed.

- **Not tested**: a real change, since the tests alter no setting. Nobody has seen Windows
  report a new name server to `name_settings_watch`; the test sets the event that Windows
  would. `change_watch`'s calls are those Windows makes when it starts. A watch that is
  never canceled therefore passes too (the spec's one surviving entry). Nor a call that
  Windows refuses, nor a real VPN. The machine it ran on has no IPv6 route out, so there
  the two agreed only on "none".

## Benchmarks

Nothing here runs per request. `iphelper_bench` measures how long each question holds the
thread that asks, which decides whether a server may ask on its loop: the name servers,
the default interface, one interface, and a watch made and destroyed. 2026-12-24, AMD
Ryzen 9 5950X (32 hardware threads, not pinned), Windows 11 build 26300, windows-clang,
WSL's load at most 0.65, Windows' CPU use at most 2%; median of five rounds (range), each
the result of `--repeat 5`:

| | each call |
|---|---:|
| `name_servers` | 2.03 ms (2.01-2.04) |
| `default_interface` | 40.1 µs (40.1-40.9) |
| `read_interface` | 1.50 ms (1.49-1.52) |
| `change_watch`, made and destroyed | 0.56 ms (0.55-0.61) |
