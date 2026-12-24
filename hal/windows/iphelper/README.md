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
- `default_interface`, `find_interface`: the interface of the default route, or the one a
  user named.
- `read_interface`: whether it runs, its first IPv4 address and mask, its IPv6 addresses.
- `change_watch`: calls a function when an address, an interface or a route may have
  changed.

API: `vtr/iphelper/network.hpp`. [USAGE.md](USAGE.md) shows it in use.

Untrusted input: none
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/iphelper/network.hpp`: all of the above.
- `src/network.cpp`: the questions to Windows.
- `src/select.hpp`: what is taken from its answers, apart so that tests can make up
  answers.

## Ownership, cancellation, allocation

The reads return values, may be made on any thread, and allocate the list Windows fills
(about 16 KiB) for as long as they run.

`change_watch` allocates nothing of its own and cannot be moved, since Windows holds its
address. Its function and context must live as long as it. The function runs on threads of
Windows' and must only wake another one, as `iocp::doorbell::ring` does; destroying the
watch waits for calls under way.

### Errors

`name_servers`, `default_interface` and `read_interface` throw `io_failure` when Windows
refuses the question, `out_of_space` when it has no memory for it, and `std::bad_alloc`;
nothing is left behind. The constructor of `change_watch` throws the first two, and
watches nothing then. "None" is a value: a count of 0, an index of 0. `find_interface`
throws nothing.

## Limits and frames

No coroutines, no frames. A list that grows during eight attempts to read it is an
`io_failure`. A read takes 1.5 to 2 ms ("Benchmarks"), and took up to 7 in a probe on a
machine with six interfaces, during which the calling thread does nothing else.

## Known hazards

- **Destroying a watch inside its own call never ends.** Windows waits for the call that
  is waiting.
- **A read holds up its thread for milliseconds.** On a server's loop, read at start and
  after a change only.
- **`default_interface` is wrong under some VPNs.** It looks at routes of length 0 alone. A
  VPN that lays 0.0.0.0/1 and 128.0.0.0/1 over the default route takes the packets, and the
  answer is still the interface under it.

## Not supported

Word of a change of the name servers alone. The name servers of one interface, those a
policy gives for one domain, and link-local ones. Setting anything.

## Verification

`iphelper_test` (16 cases), on Windows (decision 0210 item 5), in the `windows-clang`
preset. Over lists made up by the test: the order, the duplicates and the limits of the
name servers, the made-up servers that Windows lists, the choice of the default route,
addresses under duplicate detection. Over the machine's own: the loopback interface, the
default interface against `GetBestInterface`, the name servers against `GetNetworkParams`.
The last two are skipped on a machine without a network. Mutations:
`tests/mutations.json`.

- **Not tested**: a real change, since the tests alter no setting; the watch's calls are
  those Windows makes when it starts. A watch that is never canceled therefore passes too
  (the spec's one surviving entry). Nor a call that Windows refuses.

## Benchmarks

Nothing here runs per request. `iphelper_bench` measures how long each question holds the
thread that asks, which decides whether a server may ask on its loop: the name servers,
the default interface, one interface, and a watch made and destroyed. 2026-12-24, AMD Ryzen
9 5950X (32 hardware threads, not pinned), Windows 11 build 26300, windows-clang, WSL's
load at most 0.65, Windows' CPU use at most 2%; median of five rounds (range), each the
result of `--repeat 5`:

| | each call |
|---|---:|
| `name_servers` | 2.03 ms (2.01-2.04) |
| `default_interface` | 40.1 µs (40.1-40.9) |
| `read_interface` | 1.50 ms (1.49-1.52) |
| `change_watch`, made and destroyed | 0.56 ms (0.55-0.61) |
