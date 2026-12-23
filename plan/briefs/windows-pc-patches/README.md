# Patches from the Windows PC

Changes that the Windows work (phase 13g, "Windows I/O backends") needs in components it
was asked not to edit. They are the Linux lead's to apply, from the repository's root with
`git apply plan/briefs/windows-pc-patches/NAME.patch`; delete each once it has landed. All
three passed `git apply --check` on main at 14dfb5a9f (2026-12-23).

- `web-includes.patch`: main's `web_version_refused_0` to `_2` fail on every preset since
  `hpack.hpp` includes `field-coding`, which `web`'s hand-written include list lacks. With
  it, all three cases do as they should (compiled by hand with GCC 14; not run in ctest).
- `pools.patch`: `pools_test.cpp` without `fork`. Then `pools` can join the `windows` list
  in `cmake/registry.json`: its three test programs, 45 cases, passed on Windows.
- `upper-layers.patch`: `vtr/dns/detail/race.hpp`, `libraries/net/quic/examples/hq.cpp` and
  three test files without `fork` or `dirent.h`. In a scratch tree on Windows, dhcp's 53
  cases passed, http's 55 and 14, and dns's 14 and 23. These entries of
  `windows_unported_tests` in `cmake/registry.json` go with it: `dhcp_test`, `http_test`,
  `http_request_parser_test`, `dns_connect_test` and `dns_connect_dual_test`.
  `dns_connect_trace_test` stays: it also reads libstdc++'s `exception_ptr`.

What to look at in `upper-layers.patch` before it lands: none of it ran on Linux. The
children had `alarm(20)`, and `holds_in_child` has no time limit, so a client that spins
now fails at ctest's timeout; the comments that name the alarm need the same change. In
`race.hpp` the `static_assert` now checks the offset inside the new base `linked`, and no
longer that this base is first in the promise.
