# 0115: Response fields a handler always sends, on its result type's alternatives

- Status: accepted (the owner chose option B, 2026-12-17)
- Date: 2026-12-17
- Phase: 12d
- Governs: `libraries/net/web/`

## Context

`web` prepares each response head a handler can answer with at compile time, from the
statuses its result type names (`detail::text_head<Code>`, `codes_of`): the status line
and `Content-Type`, listed in `router::prepared_heads` so `http2` keeps an HPACK image of
each. A handler that always adds a field (`Cache-Control`, a `Link`) must today bind
`http::response` and call `add_field` on every request, which loses the prepared head and
checks the field at run time.

The owner (2026-12-17): the fields belong to the handler, not the route ("it is response,
not request"), and should be part of its return type, without return types growing hard
to write; an `auto` return was welcome. Different statuses on different paths (a 200 and
a 404) are the case that had to read cleanly.

## Alternatives

- **A. `auto`, with the result named once in the body** (`web::reply<...> reply; return
  reply(x);`): the same mechanism as B, but every `return` goes through the helper.
- **B. Fields on the alternatives of the declared result type** (chosen). The returns
  stay as today; the signature names the fields once, through aliases.
- **C. `auto`, with the fields written at each return and erased to a pointer to their
  image.** The 200 and the 404 already differ in type (an `item`, a `not_found_t`), so
  this needs one erased response type carrying status, body and fields. The router then
  cannot see a handler's statuses or field sets at compile time: no prepared head for
  them, no HPACK image (`http2` encodes the fields per response), and the 405, 406 and
  `Allow` answers lose what they read from the result type.
- **Fields on the route** (`web::get<"/x", h, web::fields<...>>`): refused by the owner;
  fields are the response's.

## Decision

- **1. Spelling**: a field set is a type, `web::fields<{"Name", "value"}, ...>`, declared
  once and named through an alias template (`template <class T> using cached =
  web::with<T, cached_fields>;`). A result alternative wraps in it:
  `web::result<cached<item>, no_store<web::not_found_t>>`. A plain alternative has no
  extra fields.
- **2. Returns unchanged**: a wrapped alternative converts from its inner value, so a
  handler returns `db.items[id]` or `web::not_found()` as it does without fields. The
  wrapper holds no bytes for the fields; the value is the size of the inner one.
- **3. Per alternative**: each alternative carries its own set, so a handler sends
  different fields on its 200 and its 404. A single result type (not `result`) wraps the
  same way.
- **4. Prepared at compile time**: the router folds an alternative's fields into the
  head it already derives for that status (status line, `Content-Type`, then the fields),
  and lists the head in `router::prepared_heads`, so `http2` keeps an HPACK image of it.
  Heads with the same status, content type and fields are one image per program.
- **5. Checked when compiled**: a set holding a field the connection writes
  (`Content-Length`, `Transfer-Encoding`, `Connection`, `Date`), `Content-Type` (the
  body's), or a name or value a prepared set refuses, fails to compile, with the
  field named in the message.
- **6. Pay-for-use**: a table whose handlers declare no fields carries none of this code
  (a footprint gate).

Example:

```cpp
using cached   = web::fields<{"Cache-Control", "max-age=60"}>;
using no_store = web::fields<{"Cache-Control", "no-store"}>;

web::result<web::with<item, cached>, web::with<web::not_found_t, no_store>>
find(store& db, std::uint32_t id) {
  if (id < db.count)
    return db.items[id];      // 200, JSON, Cache-Control: max-age=60
  return web::not_found();    // 404, text, Cache-Control: no-store
}
```

## Consequences

- A handler's signature says everything it can answer, fields included; its body stays
  plain.
- Return types stay written out, as handlers' are today; aliases keep them short. `auto`
  is not used.
- Fields computed at run time still need `add_field` on a bound response.
- Revisit if C++ gains a way to deduce one type from several returns.

## Evidence

The design discussion with the owner, 2026-12-17, over hello-web's `find` and `add`
handlers (`examples/hello-web/hello.cpp`); `http::prepared_head` and `head_type`
(`libraries/net/http/include/vtr/http/prepared.hpp`) already take a head with extra
fields, and `response_fields::use` sends one.
