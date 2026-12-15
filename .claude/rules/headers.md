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
- A split that moves bodies out of a class writes a template member's definition without
  `inline`, and leaves a non-template member's body in its class: an explicit `inline`
  gives clang an inline hint that an in-class body lacks, and changes `.text` (the
  drivers' split grew kvm-x86_64's virtio images by up to 1,280 bytes until it was
  dropped). Compare `.text` with the base after a split.
- `detail/` is the component's own: another component never includes it.

## What is public

- A public member that exists for one other class says so (`// For event_loop only.`), or
  is reached by friendship.
- A class the README documents as API does not live in `namespace detail`.
- A constructor that keeps a pointer or reference to an argument says it must outlive the
  object.
