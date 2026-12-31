---
paths:
  - "**/include/**"
---

# Public headers

Checked by `tools/check.py lint` (`tools/lint/source_lint.py`, ratcheted):
`header-bodies` (over 400 non-blank lines, more than half in function bodies),
`header-comment`, `type-comment`, and `heavy-include` (`HEAVY_HEADERS`: in libstdc++
`<memory>`, `<chrono>`, `<thread>`, `<format>` and the stream headers each cost about 2 s
of compile in every object that reaches them; use the narrow header, `<tuple>` for
`std::allocator_arg_t`, `__builtin_addressof` for `std::addressof`). `ci.sh deps` refuses
an include of another component's `detail/`. The rest is advice.

## What goes where

- The public header holds declarations and their contracts. Template bodies go in
  `detail/`, non-template bodies in `src/`. Exemplar: `libraries/net/http` (`server.hpp`
  plus `detail/server_head.hpp`, `server_body.hpp`, `server_response.hpp`). Code that
  several `src/` files of one library share also goes in `include/vtr/<name>/detail/`:
  check-deps refuses a quoted include in a library source.
- `detail/` is the component's own: another component never includes it.
- Before adding a public header, list what its include namespace already holds
  (`git ls-files '*/include/vtr/<ns>/*'`): components sharing a namespace (`vtr/web`:
  web, web-client, web-server, web-json) take a feature-qualified basename
  (`request_body.hpp`), since an include is resolved by path and picks either one.
- A header that is mostly `constexpr` kernels its own `static_assert`s, default arguments
  or other `constexpr` functions use (`fmath.hpp`) is split by topic into public headers
  of about 400 lines, the original including them: a constant expression needs the
  definition first, so `split_header.py` refuses to move them. Never exempt it or raise
  its entry.

### Splitting a header

A split is a pure move.

- An out-of-line template definition in `detail/` carries no `inline`: clang treats an
  explicit `inline` as an inlining hint that a body defined in its class lacks, and
  images grow. A non-template function keeps its `inline`, or its body stays in its
  class; and one that becomes a template keeps the `inline` that it had. A helper of a line or two called from a moved body stays in its class: GCC at
  `-Og` (linux-gcc) inlines a body defined in its class but not an out-of-line template
  definition.
- `tools/lint/split_header.py HEADER --dry-run` lists what moves, what stays and what it
  refuses; without `--dry-run` it writes `detail/<file>_impl.hpp`, includes it at the
  header's end, and runs `tools/lint/move_entries.py --from HEADER --to DETAIL` to move
  the ratchet, size and mutation entries that name the moved code. Move a refused body by
  hand, then run `move_entries.py` again (with two detail targets, the first run's STALE
  lines are the second's to move). Then `tools/check.py lint --fix --format-only HEADER
  DETAIL` and `tools/lint/source_lint.py --prune` (which drops the `header-bodies` and
  size entries `move_entries.py` leaves).
- Types that callers name move to another public header by hand (`split_header.py` moves
  bodies only): the old header includes the new one with `// IWYU pragma: export`, and
  the README's Files list, the CHANGELOG and `move_entries.py` follow. GCC may then emit
  the functions in another order; compare sized symbols and frames, not raw bytes.
- Before committing, prove it a move: `tools/footprint/footprint.py diff --symbols
  IMAGE -p PRESET --same` on the clang images that include the header (it builds the
  merge base in its own worktree; exit 1 when a symbol's size differs), and the same on
  linux-gcc's executables.

## What is public

- A public member that exists for one other class says so (`// For event_loop only.`), or
  is reached by friendship.
- A class the README documents as API does not live in `namespace detail`.
- A constructor that keeps a pointer or reference to an argument says it must outlive the
  object.
