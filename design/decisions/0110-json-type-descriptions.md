# 0110: How a type describes its JSON mapping

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-15
- Phase: 12g
- Governs: `libraries/formats/json/`, `libraries/net/web-json/`, `examples/hello-web/`,
  `tests/hello-minimal/`

## Context

Decision 0108 items 1 to 7 bind a C++ type to JSON for `web`'s handlers: a handler that
returns a type answers it as JSON, a parameter of that type is read from the request body.
C++23 has no reflection, so the type must say, beside its members, which member is which
JSON name. Phase 12g's (a) asks for a record that compares three ways of saying it and
picks one. The way chosen must be one declaration beside the members, cost nothing at run
time beyond the walk itself (no table built at start, no static initializer, no virtual
call), work in a freestanding image, and give the compiler enough to refuse a mistake (a
member of a type JSON cannot hold, two members with one name).

## Alternatives

**(a) Names and member pointers in a constexpr list.**
`static constexpr auto json = json::fields("id", &item::id, "name", &item::name);`
A type the application cannot edit gets the same list from a free function found by
argument-dependent lookup, `json_fields(json::type_t<T>)`. The list is a value of a
literal type (a tuple of name and member-pointer pairs), walked by a fold; the names are
checked at compile time (unique, nothing JSON would need to escape). It names each
member twice (as a string and as a pointer), lets a member be left out (a cache, a
lock), lets the JSON name differ from the C++ name (`"user-id"`), and works for a class
with private members (the list is inside it) and with base classes. Every compiler in the
tree accepts it inside the class (a member pointer needs the member declared, not the
class complete).

**(b) Aggregate decomposition plus names.**
`static constexpr std::string_view json_names[] = {"id", "name"};` and the members found
by structured binding (`auto& [a, b] = value;` for a counted arity, found by the
`T{any, any, ...}` probe). One mention per member, but: the order of the names must match
the declaration order with nothing to check it (a reordered member silently swaps two
JSON members of the same type); only aggregates with public members and no base qualify;
every member is in the JSON (no member left out); the arity probe is a ladder of
`if constexpr` up to a fixed count (a member past it is a compile error far from the
cause), and its instantiations cost compile time per type.

**(c) A macro.** `VTR_JSON(item, id, name)` expands to (a)'s list, naming each member
once. The tree has no macro in an application's API: `web`'s routes, results and options
are types and values. A macro cannot rename a member, its errors point into its
expansion, and stringizing ties the JSON name to the C++ identifier (`delete_`, a keyword
clash, cannot be "delete").

## Decision

- **1. The description**: (a). A type is described by a static data member
  `json` holding `json::fields(name, member pointer, ...)`, or by a free function
  `json_fields(json::type_t<T>)` returning one, found by argument-dependent lookup
  (decision 0108 item 1). `json::described<T>` is true for either; the member is used when
  both exist.
- **2. Checked when it is built**: `fields` is `consteval`; a name that is empty, repeated,
  or holds a byte JSON escapes (`"`, `\`, a control byte) or a non-ASCII byte is a compile
  error, and so is one member pointer under two names (a body could set it twice, past
  the duplicate check). So the writer writes names as they are, and the reader compares
  raw names with `raw_equals`. A member of a type the binding does not map (decision
  0108 item 1's list) is a compile error where the type is read or written (`readable`,
  `writable`), not in `fields`, which does not know which of the two the type is for.
  `fields()` with no members describes an empty object: a type is an object whose
  unknown members are skipped by default (item 3), so a type with none yet, or an action
  route's empty body, is described like any other.
- **3. Unknown members**: ignored by default; a last argument `json::refuse_unknown`
  refuses them (decision 0108 item 5).
- **4. Optional members**: a `std::optional<M>` member is optional; every other member is
  required on read (decision 0108 item 7).

## Consequences

- Each JSON name is written once in the program, as a string literal beside the member
  it names; the walk over a type is a fold over a tuple known at compile time, so a type
  that is only written instantiates no reader code and the other way round.
- The application writes each member twice; a member left out of the list is not in the
  JSON (intended for caches and locks, a mistake otherwise, which review catches).
- Revisit when the tree's compilers have C++26 reflection (P2996): the list can then be
  derived, with (a)'s list kept for renames.

## Evidence

- `research/web-minimal-api.md` section 5 (the `json::fields` draft, 2026-12-13).
- Probe, 2026-12-15: `static constexpr auto json = fields("id", &item::id)` inside
  `item`, with `item` incomplete, compiles with g++-14 and clang++-20 at `-std=c++23`
  (`json_fields_test` holds the form).
