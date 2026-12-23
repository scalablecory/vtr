# Patches from the Windows PC

Changes that the Windows work (phase 13g, "Windows I/O backends") needs in components it
was asked not to edit. They are the Linux lead's to apply, from the repository's root with
`git apply plan/briefs/windows-pc-patches/NAME.patch`; delete each once it has landed.

On 2026-12-23 all four were applied together on the `windows` branch, which had main at
397aa2bd4 merged, and taken out again. The tests named below passed on `windows-clang`,
`linux-gcc` and `linux-clang`, `web_arena_test` on `linux-asan` too. `hq.cpp` was only
compiled, on Windows. The entries of `windows_unported_tests` in `cmake/registry.json`
that a patch makes needless go in the same commit.

- `web-includes.patch`: main's `web_version_refused_0` to `_2` fail on every preset since
  `hpack.hpp` includes `field-coding`, which `web`'s hand-written include list lacks. With
  it all three pass.
- `pools.patch`: `pools_test.cpp` without `fork`. Its entry: `pools_test`.
- `upper-layers.patch`: `http_test.cpp` without `fork`, `http_request_parser_test.cpp`
  without `dirent.h`, and one line of `libraries/net/quic/examples/hq.cpp`, which took an
  iterator for a pointer. Their entries: `http_test`, `http_request_parser_test`.
- `web-arena.patch`: `web_arena_test.cpp` without `std::aligned_alloc`, which Microsoft's
  library lacks. Its entry: `web_arena_test`.
