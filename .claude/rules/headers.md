---
paths:
  - "**/include/**"
---

# Public headers

Advice today: phase 13h's B14 ratchets the size rule and B8 enforces the `detail/` include
rule in `ci.sh deps`; until they land, nothing checks these.

## What goes where

- The public header holds declarations and their contracts. Template bodies go in
  `detail/`, non-template bodies in `src/`. A public header past about 400 lines that is
  mostly function bodies is split that way. Exemplar: `libraries/net/http`
  (`server.hpp` plus `detail/server_head.hpp`, `server_body.hpp`, `server_response.hpp`).
- `detail/` is the component's own: another component never includes it.

## What is public

- A public member that exists for one other class says so (`// For event_loop only.`), or
  is reached by friendship.
- A class the README documents as API does not live in `namespace detail`.
- A constructor that keeps a pointer or reference to an argument says it must outlive the
  object.
