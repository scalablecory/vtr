---
paths:
  - "**/include/**"
---

# Public headers

Ratcheted: `tools/check.py lint` fails a public header over 400 non-blank lines with
more than half of them in function bodies (`header-bodies`, `tools/lint/source_lint.py`;
a listed one may not grow), one that does not open with a comment, and a public type
with a body or a concept that has no comment (`header-comment`, `type-comment`).
`ci.sh deps` refuses an include of another component's `detail/` (`check_deps.py`,
`foreign-includes.json`). Ratcheted: a header under `include/` (`detail/` too) that
includes `<memory>`, `<chrono>`, `<thread>`, `<format>` or a stream header (`heavy-include`,
the list is `HEAVY_HEADERS` in `source_lint.py`): in libstdc++ each pulls `<ostream>` and
`<format>`, about 2 s of compile in every object that reaches it. Use the narrow header
(`<tuple>` declares `std::allocator_arg_t`; `__builtin_addressof` for `std::addressof`).
The rest of this file is advice.

## What goes where

- The public header holds declarations and their contracts. Template bodies go in
  `detail/`, non-template bodies in `src/`. A public header past about 400 lines that is
  mostly function bodies is split that way. Exemplar: `libraries/net/http`
  (`server.hpp` plus `detail/server_head.hpp`, `server_body.hpp`, `server_response.hpp`).
- A split is a pure move. An out-of-line template definition in `detail/` carries no
  `inline`: clang gives an explicit `inline` an inlining hint that a body defined in its
  class lacks, and the storage split grew `storage_demo_uefi` by 5440 bytes until it was
  dropped (the drivers' split, kvm-x86_64's virtio images by up to 1,280). A non-template
  function keeps its `inline`, or its body stays in its class.
- The procedure: `tools/lint/split_header.py HEADER --dry-run` lists what moves, what
  stays and what it refuses (with the reason); without `--dry-run` it writes
  `detail/<file>_impl.hpp`, includes it at the header's end, and runs
  `tools/lint/move_entries.py --from HEADER --to DETAIL`, which moves the ratchet, size
  and mutation entries that name the moved code (dedenting a `from` that left its class).
  Move a refused body by hand, then run `move_entries.py` again. Then `tools/check.py lint
  --fix --format-only HEADER DETAIL` and `tools/lint/source_lint.py --prune`. Before
  committing, compare per symbol the clang images that include the header with main's:
  `tools/footprint/footprint.py diff --symbols --base main IMAGE -p PRESET --same` builds
  main in its own worktree and the branch here (a medium-load step: two builds of the
  image), and exits 1 when any symbol's size differs. Compare linux-gcc's executables
  too: GCC at `-Og` (linux-gcc's Debug) inlines a body defined in its class but not an
  out-of-line template definition, so a small helper on a hot path changes codegen when
  moved (`mdns::responder::kinds_of` and `tls::server::retry_invariant` grew nine
  linux-gcc examples by 22 to 49 bytes until they went back into their classes). Such a
  helper, a line or two called from a moved body, stays in its class.
- `move_entries.py` notes: with two detail targets, or two headers sharing a spec, the
  first run prints STALE for entries the second run moves (harmless); it drops neither
  `header-bodies` nor file-size entries, which `--prune` does.
- A header that is mostly `constexpr` kernels its own `static_assert`s, default arguments
  or other `constexpr` functions use (`fmath.hpp`) can't move them to a `detail/` file
  included at its end: a constant expression needs the definition first, and
  `split_header.py` refuses them. Split it by topic into public headers of about 400
  lines, with the original header including them; never exempt it or raise its entry.
- `detail/` is the component's own: another component never includes it.

## What is public

- A public member that exists for one other class says so (`// For event_loop only.`), or
  is reached by friendship.
- A class the README documents as API does not live in `namespace detail`.
- A constructor that keeps a pointer or reference to an argument says it must outlive the
  object.
