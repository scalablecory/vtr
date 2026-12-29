# 0255: Data in and out: JSON, web addresses, header bytes

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-25)
- Date: 2026-12-25
- Phase: 12m (the batch "data in and out")
- Governs: `libraries/formats/json/`, `libraries/net/uri/`, `libraries/net/field-coding/`,
  `libraries/net/web-json/`, `libraries/core/members/`,
  `tests/freestanding/data_probe.cpp`

## Context

Four libraries take data apart correctly, and leave the way in and out to the program.
Their guides (12l) show it: an arena for a file of settings, a loop that counts lines, a
function that everybody needs to keep a redirect on the own site, a size check that must
stand before each write. Phase 12m lists these lines. This record says which calls replace
them, and which do not come now.

What the owner said that bears on it:

- "for the ones where that isn't the case, we should put them into a new phase for
  improving the APIs itself from the perspetive of a shippable highly concise and
  understandable example." (2026-12-23)
- "the goal is that the usage has beautiful exciting UX with a confident flexibility and
  feature set" (2026-12-23).
- "When I look at async code I look at these things: Where is it allocating? How large is
  its coroutine object? Is error handling simple?" Nothing here is a coroutine. The first
  and the third question have a table each, below.

The calls are Claude's, from writing the programs. The owner has not asked for them one by
one.

## The programs, as their author would write them

They were written before the calls and are the specification. Now that the calls are
there, the guides' programs have taken them in: `json_first`, `json_backup`,
`json_forecast` and `json_board` in `json`, `uri_first` and `uri_login` in `uri`,
`field_coding_write` in `field-coding`, and `web_json_first` and `web_json_check` with
their `house.hpp` in `web-json`. The heart of each, as it was written:

**`json`**: settings with their defaults beside them, and a mistake with its place.

```cpp
struct settings {
  std::string target;
  std::uint16_t keep_days = 30;
  std::vector<folder> folders;
  static constexpr auto json =
      json::members(json::or_default(&settings::keep_days), json::refuse_unknown);
};

const auto wanted = json::read<settings>(text);
if (!wanted)
  std::println("{}:{}", file, json::explain(text, wanted.error()));
```

```text
type.json:5:30: value of the wrong type (/folders/1/skip)
      {"path": "/etc", "skip": "*.tmp"}
                               ^
```

```cpp
file << json::to_text(mine, json::indented);
const auto now = json::read_at<double>(answer, "/now/temperature");
for (const auto& next : json::each<hour>(answer, "/hours"))
  if (!next)
    return complain(json::explain(answer, next.error()));
  else if (next->temperature < 0)
    std::println("{} degrees at {}", next->temperature, next->at);
```

**`uri`**: to the login page and back, and never to another site.

```cpp
const std::string link = uri::with_query("https://shop.example/login", {{"next", page}});

const uri::form sent(parts->ref.query);
const auto user = sent.text("user");
const auto next = uri::resolve_same_origin(home, sent.text("next").value_or(""));
return login{*user, next.value_or(std::string(home))};
```

**`field-coding`**: a header for HTTP/3, without a pointer.

```cpp
fc::writer out(room);
out.string(name, {.prefix = 3, .bits = secret ? 0x30 : 0x20, .lowercase = true});
out.string(value);
return out.written(); // empty: `room` is too small
```

**`web-json`**: what a room may be asked for stands in the struct, and a test is a line.

```cpp
struct wish {
  std::string name;
  double wanted = 0;
  static constexpr auto json = json::members(json::at_most(20, &wish::name), json::refuse_unknown);
  std::optional<web::problem> check() const {
    if (wanted < 5 || wanted > 30)
      return web::problem{"between 5 and 30", "/wanted"};
    return std::nullopt;
  }
};
const auto got = web::testing::ask(app, "PUT", "/rooms/0", R"({"name":"kitchen","wanted":95})");
// 422 {"title":"Unprocessable Content","status":422,"detail":"between 5 and 30","pointer":"/wanted"}
```

## What the best peers do

From their documentation, read on 2026-12-25. Only the ideas are taken.

| Question | Peers |
|---|---|
| A struct from a text | [glaze](https://github.com/stephenberry/glaze): `glz::read_json<my_struct>(buffer)` gives a `std::expected`, and finds the members of an aggregate by itself |
| A member that is absent | glaze and [nlohmann](https://json.nlohmann.me/api/macros/nlohmann_define_type_intrusive/)'s `..._WITH_DEFAULT` keep the struct's value, for all members. [serde](https://serde.rs/field-attrs.html) refuses, unless the member has `#[serde(default)]`. simdjson refuses, unless it is a `std::optional` |
| The place of a mistake | glaze: `format_error(error, buffer)` gives a text. [serde_json](https://docs.rs/serde_json/latest/serde_json/struct.Error.html): `line()` and `column()`, both from 1 |
| Elements one by one | [Go](https://pkg.go.dev/encoding/json): `Token`, then `More` and `Decode` in a loop. [simdjson](https://github.com/simdjson/simdjson/blob/master/doc/basics.md): a range, with the error in each element |
| Depth | serde_json 128, glaze 256, simdjson 1,024 |
| Memory from a stranger's text | glaze has optional limits, for all lists or for one member (`glz::max_length`), and none as its default ([security](https://github.com/stephenberry/glaze/blob/main/docs/security.md)) |
| Writing an address | Go's `net/url`: `QueryEscape`, `PathEscape`, `Values.Set`, `JoinPath`. [Boost.URL](https://github.com/boostorg/url): setters that escape, and `params()` |
| Reading one as a browser | [ada](https://github.com/ada-url/ada) follows the [WHATWG URL standard](https://url.spec.whatwg.org/) |
| Staying on one's site | none of the pages read has a call for it |

## Alternatives

- **Every member keeps its default when it is absent,** as in glaze. It is the shortest
  form, and `json` refuses today: then `prot` for `port` starts a server on the wrong port
  without a word. One word for each exception is the better trade (item 3).
- **The default inside a `std::optional` is kept.** It is lost today without a word. But
  that is what a described type does now, and a stored `null` would change its meaning.
  `or_default` says it where it is wanted.
- **The one-line `read` takes a `std::string_view` member too,** and keeps the memory for
  its escapes beside the struct. The guide's wish says so. Then the struct may not be
  copied out of the result, and `read<settings>(load(file))` compiles and dangles. The one
  line is for structs that own what they hold (item 2). **This is less than the wish.**
- **Containers named in `json`,** by including `<string>` and `<vector>` in its headers.
  Every board that uses `json` would pay their compile time, and a class of the program's
  own that has the same calls would not be taken.
- **A default limit for the memory of a read.** A limit that nobody set refuses a good
  file one day. `INTENT.md`: "If nobody configures a limit, there is none". The bound can
  be asked for instead, while the program is compiled (item 9).
- **`parse` gives a `std::expected`** with what is wrong. Its callers in `web` and `http`
  would change, and each server would carry the texts. A second call after the refusal
  costs a server nothing (item 17).
- **`same_origin` says no to a name and password,** as the guide's `same_site` does. The
  standard says that they are no part of an origin. A function with the standard's name
  gives the standard's answer, and the redirect has a call of its own (items 15 and 16).
- **A new value `too_long` in `field_coding::error`.** `http2` turns that enumeration into
  its own by position, so a fourth value would become another error there. `read_text` has
  an enumeration of its own (item 21).

## Decision

### For all four

- **1. Additions.** No call that exists changes its meaning, its result or its text, and
  no file outside the four has to change. Calls that need a heap are in headers of their
  own, `<vtr/json/json.hpp>` and `<vtr/uri/text.hpp>`, which no other header includes. So
  a board that does not ask for them gets neither `<string>` nor `operator new`.
  `json::explain` and `uri::explain` have one job in both: a text for a person.

### `json`: reading

- **2. `read<T>(text)`** gives `std::expected<T, json::mistake>`. `T` owns all that it
  holds. With a `std::string_view` in it the call does not compile, and the message names
  the two ways out: a `std::string`, or `read<T>(text, arena)`, which stays.
  - A `mistake` has `code`, `offset`, `line`, `column` and `pointer`, a `std::string`. It
    points at nothing.
  - `line` and `column` count from 1, and a column is a character, not a byte.
  - For a program without a heap, `json::place_of(text, offset)` gives line and column.
- **3. `json::members(...)`** describes a struct by all of its members, under the names
  that they have in C++. What is special about one is said once, in any order:
  - `json::or_default(&settings::keep_days, ...)`: may be absent, and then keeps the value
    that it has in the struct. `null` is not absent: it is a wrong type, as today, except
    for a `std::optional`, which it empties.
  - `json::at_most(20, &wish::name)`: the most elements of a list, or bytes of a text.
    More is `too_long`, before memory is taken for it.
  - `json::refuse_unknown`, as in `fields`.

  Both member words are taken by `json::fields` too, in the place of the member pointer:
  `"port", json::or_default(&settings::port)`.
  - It works for a struct without a base class, a private member, a constructor or a C
    array, with up to 32 members. Any other does not compile, and the message says to
    write `fields`.
  - It is asked for in each struct. No type becomes JSON because it happens to be a
    struct: that would change what `web` does with a result today.
  - **Two things to know, and the guide says them first:** renaming a member changes the
    JSON, and a member that is added later is in the JSON, also one that nobody outside
    should see. For an answer that strangers read, `fields` is the careful choice.
  - This amends decision 0110, item 1, which chose the list because the names could not be
    checked against the members. Here the compiler gives the names, so there is nothing to
    check. The list stays for all that 0110 lists: other names, private members, members
    left out.
- **4. Containers are known by their shape,** without an include: a text (`std::string`),
  a list (`std::vector`), and a sorted map with texts as names (`std::map<std::string,
  T>`), as JSON objects. The `std::pmr` ones have the same shape. Reading fills the
  container that the struct was made with, emptied first when the text has the member, so
  one that names its memory in the struct keeps it.
  - `std::deque` is not taken: it cannot be told how many elements come, so what it asks
    for has no bound that this record could state (item 9).
  - **`std::span<const T>` is to a list what `std::string_view` is to a text:** wherever
    memory is given (`read(text, arena)`, `read_next`, a body in `web`), a list of any
    length has its elements there, taken once at their exact size, and goes with that
    memory. Without memory to put them in it does not compile. The elements are not
    destroyed, so they are of types that need it not. The pair to teach: `std::vector` and
    `std::string` for what is kept, `std::span` and `std::string_view` for what is only
    looked at. The owner, 2026-12-13: "every request or response should have an Arena
    associated with it for any allocations that need to be made. the Arena is specified by
    the caller, so the caller can control the ultimate lifetime of things."
  - `std::unordered_map` does not compile: its hash has no secret, so a stranger can
    choose names that all collide. The message says so, and names `std::map`.
  - A name twice in a map is `duplicate_member`, as in a struct.
  - `float` is a member type as well, read and written with the shortest digits of a
    `float` (decision 0253, item 6).
- **5. `explain(text, mistake)`** gives the lines shown above. The text may be a
  stranger's: at most 72 characters of the line are shown, those around the mistake, and
  whatever is no printable character is a `?`, also in the member's name. So no text can
  send a command to the terminal.
- **6. `read_at<T>(text, "/now/temperature")`** reads one value by its JSON Pointer (RFC
  6901, sections 3 to 5), the notation that the mistakes already use. The whole text is
  checked, also behind the value, and a name on the way that is there twice is refused. So
  half an answer is never believed. A value that is not there is `missing_member`, and so
  is a pointer that is none. At most 64 levels lie above the value, or it is `too_deep`.
- **7. `each<T>(text, "/hours")`** goes through a list of any length with memory for one
  element. Each round gives a `std::expected<T, mistake>`, and one with a mistake is the
  last. When the list has ended, the rest of the text is checked, and a mistake there is
  one more round. So a loop that saw no mistake has seen a whole, good text; what it did
  before may have to be undone, and the guide says that. An empty list has no round, and a
  missing one has a mistake.
- **8. Below them, for a board,** on `json::reader`, without a heap:
  - `in.find("now")` goes to the value of that member in the object that comes next;
  - `in.more()` says whether the list or object that is open goes on, and is false after
    an error, so that a loop on it always ends;
  - `json::read_next<hour>(in, notes)` reads the value that comes next, with offsets in
    the whole text. An object is looked at once, not twice as today. A refusal ends the
    reader (`in.refuse(code)`, which a program may call too), so the loop ends with it.
- **9. What a stranger's text can cost** is bounded by its length, and each bound can be
  seen:
  - **Depth**: that of the struct and 16 more, as today. A type that contains itself does
    not compile, so the depth is always known. The stack does not depend on the text.
  - **Memory**: a list is counted in the text before anything is taken for it, by its
    commas, and takes its room once, at the exact size. So nothing is copied while it
    grows, and in an arena nothing is left behind. A text takes at most twice its length.
    `json::most_memory<settings>(64 * 1024)` is the largest sum of the bytes asked for, a
    constant that a `static_assert` can hold. It leaves out the struct itself, a
    refusal's pointer and what an allocator adds to a piece.
  - **The factor is not small.** Measured with texts of 65,000 bytes: `[0,0,...]` into a
    `std::vector<int>` takes 2.0 bytes for each byte of text, into `double`s 4.0;
    `["","",...]` into strings of 32 bytes takes 10.7. A list of structs of 1,012 bytes
    **in which nothing is required** takes 336: `[{},{},...]`. One required member mends
    it, or `at_most`. The guide shows this next to "limit the length".
  - **Time**: linear in the text, but for a map, which compares names.
  - The program sets the length of the text, `at_most`, and the memory of a `pmr`
    container. Nothing else is limited, and nothing is limited in silence.

### `json`: writing

- **10. `to_text(value)`** gives a `std::string`, and `to_text(value, json::indented)` one
  for people: two spaces for each level, laid out as JavaScript's
  `JSON.stringify(value, null, 2)` does. For other writers, `writer_options{.indent = 2}`,
  chosen while compiling: without it, the writer has no code for it. `json::string_sink`
  is the sink of the guide's ten lines.
  - A NaN, an infinity or a text that is not UTF-8 throws `vtr::invalid_argument` or
    `vtr::malformed_data` with `json`'s code. They are in the program's own data, and a
    text that nobody checked would be the worse surprise. `json::write` with its
    `complete()` stays for who wants a value, as a server does. When the heap is full,
    `to_text` throws `vtr::out_of_space` with `json`'s `overflow`: the writer's sink is
    `noexcept`, so the `std::bad_alloc` cannot pass through it.
- **11. One answer for each number type.** `value()` takes `float`, `double` and
  `long double`, as today, and types of up to 64 bits that a `double` holds exactly. A
  `__float128` or `std::float128_t` does not compile, whatever the compiler's options are:
  the caller writes `static_cast<double>(x)` and sees the rounding. `long double` goes on
  being rounded to a `double`, because refusing it would break programs that compile
  today. `value(float)` goes on writing the digits of the `double`, for the same reason;
  `out.single(x)` writes those of the `float`, and a `float` member uses it. `log` has the
  same defect and is not in this batch.

### `uri`

- **12. `encode(text)`** escapes every byte but letters, digits, `-`, `.`, `_` and `~`,
  the unreserved characters of RFC 3986, section 2.3. So the result is right in each part
  of an address, and every reader decodes it to the same bytes. The standard leaves open
  which reserved characters may stand unescaped in a part; this call always escapes them.
  - `encode(text, uri::plus::space)` gives, byte for byte, what a browser's form sends:
    the `application/x-www-form-urlencoded` serializer of the WHATWG standard, with `+`
    for a space, `*` as it is and `%7E` for `~`.
  - With an arena, `encode(text, arena)`. A text with nothing to escape comes back as it
    is, as from `decode`. Without either, `encoded_size` and `encode_into`.
- **13. `with_query(address, {{"next", page}, ...})`** sets parameters: those of the same
  names go, the new ones follow at the end, in order, and all others stay byte for byte. A
  `#place` stays at the end. A space is `%20`, which the form decoder and the plain one
  both read as a space.
- **14. `with_path(address, {"files", name})`** puts names behind the path. A `/` in a
  name is `%2F`, so one name is one step. **`.`, `..` and an empty name are refused:**
  escaped or not, every browser takes `..` as a step up (the WHATWG standard counts
  `%2e%2e` as one), so such a name cannot be written into an address.

  Items 13 and 14 throw `vtr::malformed_data` when the address is none, and item 14
  `vtr::invalid_argument` for such a name. The address is mostly a constant of the
  program. For one from a stranger, `parse` is the question to ask first, and the guide
  does. Both take a span of parameters or names, too, for those that only the running
  program knows.
- **15. `same_origin(a, b)`** follows RFC 6454, sections 4 and 5, over addresses as RFC
  3986 reads them: scheme, host and port are the same, in any capitals, with an escaped
  letter as the letter, and the usual port as if it were written. A name and password are
  no part of an origin, there as in the [HTML
  standard](https://html.spec.whatwg.org/multipage/browsers.html). The schemes are `http`,
  `https`, `ws`, `wss` and `ftp`, which are those with such an origin in the WHATWG
  standard. Everything else is `false`, also compared with itself: `file:`, `data:`, no
  scheme, no host, a port over 65535, and what does not parse.
  - **What it promises:** a yes means that a browser that accepts both addresses gives
    them one origin. A no can be too careful (the table below).
  - It allocates nothing.
- **16. `resolve_same_origin(home, link)`** is the redirect that stays: the link put
  together with `home` and normalized, or nothing. Nothing when it is no address, has
  another origin, or has a name and password before the host, which RFC 9110, section
  4.2.4, says to treat as an error in an address from an untrusted source. What was
  compared is what comes back, a whole address, and only that is to be sent. With an arena
  it gives `outcome::malformed` for all three.
- **17. What is wrong with an address:** `explain(link)` says "a space after
  https://example.com/my". Only bytes that were already checked are repeated, at most 40
  of them, so the text is safe to print. **It never repeats a name or password,** because
  such a text ends in a log: what stands before the last `@` is `***`, and a mistake
  inside of it is named without its character. A password with a `/` or an `@` in it ends
  for no parser where its owner thinks, so nothing before that `@` is shown, whatever it
  is. Below it, `find_mistake(link)` gives a place and a code, and `describe(code)` a
  text, without a heap. All of it is called after a refusal and linked only then.
- **18. Smaller:** `parts->host()`, `parts->port()` (the usual one of the scheme when none
  is written) and `parts->userinfo()`, which are calls and not members, so a `reference`
  stays as large as it is. `normalize(link)`, `resolve(base, link)` and `decode(text)`
  with a `std::string` in a `std::optional`: only one thing can be wrong, so there is
  nothing to tell apart. `uri::form sent(query); sent.text("user")`: the first parameter
  of that name, decoded as a form's. For an arena, `decode(..., plus::space)` stays.

**Where a browser reads otherwise.** The left column is what a stranger may put into
`next`; `home` is `https://shop.example/`. "WHATWG" is the URL standard. The rows but the
last are in `uri_browser_test`, which asks a real browser (Evidence).

| `link` | RFC 3986, and `uri` | A browser (WHATWG) | `resolve_same_origin` |
|---|---|---|---|
| `/\evil.example` | no address: `\` is no character of one | goes to evil.example, `\` counts as `/` | nothing |
| `\\evil.example` | no address | goes to evil.example; Chromium on Windows to its file share, `file://evil.example/` | nothing |
| `/<tab>/evil.example`, or a line break | no address | removes it, goes to evil.example | nothing |
| a space before or behind | no address | removes it | nothing |
| `//evil.example` | another host | the same | nothing |
| `///evil.example`, `https:///evil.example` | an empty host | goes to evil.example | nothing |
| `https:evil.example` | a scheme and a path, no host | a path on the shop's own site, as the schemes are equal | nothing |
| `//ann:pw@shop.example/` | the shop, with a name | the same, and it may send the name | nothing |
| `//shop.example@evil.example/` | evil.example | the same | nothing |
| `/.//evil.example` | a path of the shop | the same | the whole address, `https://shop.example//evil.example` |
| `//SHOP.example:443/`, `//sh%6Fp.example/` | the shop | the same | the address, in its normal form |
| `//shop.example:0443/` | the shop, port 443 | the same | the address |
| `//shöp.example/` | no address | `xn--...`, by IDNA | nothing |

Hosts that are one for a browser and two for `same_origin`, so that it says no: `127.1`,
`0x7f.1` or `2130706433` and `127.0.0.1`; `[::1]` and `[0:0:0:0:0:0:0:1]`; `shop.example`
and `shop.example.` are two for both. RFC 6454 compares the host's text, and RFC 3986
knows numbers as an IPv4 address only in four decimal parts. **None of this keeps a server
from being sent to its own inside:** a name can lead to any address, so the guide keeps
its advice to look at the address that one connects to.

### `field-coding`

- **19. `writer`,** in `<vtr/field_coding/writer.hpp>`, over a `std::span<std::byte>`:
  `integer(value, prefix, bits)` and `string(text, {.prefix, .bits, .lowercase, .pack})`.
  It is `constexpr` and allocates nothing.
  - **It cannot leave the span.** Each call measures first, and writes all of its bytes or
    none. After one that did not fit nothing more is written, so a header is never sent
    with a hole in it.
  - `written()` is what was written, and empty when something did not fit; `fits()` says
    which. `needed()` is how many bytes all calls together take, also when they did not
    fit, so a second try knows its size.
  - A prefix outside 1 to 8 (1 to 7 for a text), bits that lie in the prefix, and a number
    below 0 or above 2^62 - 1 are mistakes in the program: they panic, or do not compile
    in a constant.
- **20. Words for the switches:** `.lowercase = true` and `.pack = false` say at the call
  what `true` and `false` do not.
- **21. `read_text(in, at, room)`** is `read_string` and `decode_string` in one: the
  `std::string_view` in `room`, or `text_error::broken` or `text_error::too_long`, with a
  `describe`. A text that is too long can no longer be read past the end of `room`.
  `read_integer(in, at, prefix)` does the same for a number, so a loop has one position
  that both move, and `describe` has words for its errors, too. Both take the prefix as
  `writer` does, and panic for one that no byte has.
- **22. Nothing of `hpack` and `qpack` changes.** `integer.hpp` and `huffman.hpp` are not
  edited, so what those two compile stays the same to the byte (Evidence).

### `web-json`

- **23. A body may have standard containers,** by item 4. The router's call is `noexcept`,
  so `web-json` turns a `std::bad_alloc` into a 503, only for types that can throw one.
  The limit of a body is its length (`web::json_limit`, `max_body`), and item 9 gives the
  factor: the guide has `most_memory` in a `static_assert` beside `json_limit`. `at_most`
  holds here too, since it is in the struct. A list that is only looked at is a
  `std::span`, in the request's arena (item 4).
- **24. `check()`:** a struct that is read from a body may have a member function that
  returns `std::optional<web::problem>`. `web-json` calls it before the handler. A problem
  is answered with 422 and the body of RFC 9457, in the same form as today's 400, and the
  handler is not called. So 95 degrees cannot reach any handler, and no handler has to
  remember to ask. A `check` of another form does not compile, and neither does a body
  without one that has a member with one: both would be passed over in silence. The body's
  own asks its members'. What a `check()` throws goes where a handler's exception goes.
- **25. Lists that own their elements are results:** `json::bounded<room, 8>`,
  `std::vector<room>`. A `std::span` stays for what the program keeps, without a copy.
- **26. `web::testing::ask(app, "PUT", "/rooms/0", json)`,** in
  `<vtr/web/testing/ask.hpp>`: `status`, `body`, `content_type` and `location`. A fifth
  argument, `ask_options`, sets the host and the `Content-Type`. An answer may have 64 KB.
  A table with a coroutine in it does not compile, with a message, where the guide's
  function gives a 200 without a body today.

## Where it allocates, and what it says when it cannot

| Call | Memory | When it cannot |
|---|---|---|
| `json::read(text)`, `read_at`, `each` | the containers of `T`, by their own allocator; a `std::string` for the pointer of a mistake | a value, `mistake`: a stranger's text (0096, item 4.3) |
| `json::explain`, `to_text` | one `std::string` | `to_text` throws (item 10) |
| `json::read_next`, `find`, `more`, `place_of` | none; escapes in the arena given | a value |
| `uri::encode`, `with_query`, `with_path` | one `std::string` | `encode` always can; the others throw (item 14) |
| `uri::normalize`, `resolve`, `resolve_same_origin`, `form::text`, `explain` | one or two `std::string`s | no value |
| `uri::same_origin`, `find_mistake`, `host()` | none | `false`, no value, an empty host |
| the arena forms | one piece of the arena | `outcome`, with `no_room` as today |
| `field_coding::writer`, `read_text` | none | an empty `written()`; a value |
| `web::json` bodies | the containers, the request's arena | 400, 413, 422, 503 |

When the heap has no more, a container throws `std::bad_alloc`, as in the program's own
code, and these calls let it through (decision 0096); only `web-json` answers it.
`read(text, arena)` is `noexcept` today and stays so, but for a type with a container of
item 4 and for one whose own default value may throw, which ended the program.

**What it costs a program that does not use it: nothing,** as `footprint.py diff` of
`hello_web` shows (Evidence).

**What it costs one that does:** the bytes that one use adds to a program for Linux with
strings and vectors already in it, `-Os`, unused functions removed, all of the library
below the call included. The struct is one of four members with a list of structs in it.

| Call | GCC 14 | Clang 20 |
|---|---|---|
| `json::read<settings>(text)` | 14,618 | 15,537 |
| the same, with `json::explain` | 19,320 | 20,699 |
| `json::to_text(value)` | 10,592 | 10,892 |
| `json::to_text(value, json::indented)` | 10,770 | 11,124 |
| `json::read_at<double>` | 16,954 | 16,526 |
| `json::each<folder>` | 15,914 | 16,418 |
| `uri::parse`, for comparison | 3,835 | 3,220 |
| `uri::encode` | 1,411 | 2,056 |
| `uri::with_query` | 9,919 | 9,452 |
| `uri::with_path` | 8,872 | 8,073 |
| `uri::same_origin` | 5,390 | 4,872 |
| `uri::resolve_same_origin` | 11,329 | 10,438 |
| `uri::explain` | 10,120 | 10,572 |
| `uri::form::text` | 3,040 | 2,891 |
| `field_coding::writer`, one integer and two texts | 4,366 | 4,860 |
| the same with `encode_integer` and `encode_string`, unchecked | 2,798 | 2,949 |
| `field_coding::read_text` | 2,511 | 2,778 |

## What each friction gets

| Friction (12m) | Answer |
|---|---|
| `json`: containers that allocate | item 4 |
| an arena for a file of settings | item 2, less than the wish for `std::string_view` |
| counting lines | items 2 and 5 |
| `value_or(4)` | item 3, `or_default` |
| every name twice | item 3, `members` |
| `string_sink` | item 10 |
| `bool find(...)` | items 6 and 8 |
| offsets from the reader to a struct | items 7 and 8 |
| "output buffer full" for two things | **in part:** `explain` and `describe(read_failure)` say "no memory left" for reading. When a program's own `write` gave `false`, the text stays: only the program knows why |
| one line for everything | item 10, `indented` |
| "a document tree" (the same line of the README) | Not now |
| `__float128` | item 11 |
| `uri`: encoding, and a query's parameters | items 12 and 13 |
| `parse_authority` after `parse` | item 18 |
| "not an address" | item 17 |
| `room[8192]` | item 18 |
| `same_site` | items 15 and 16 |
| four steps to a parameter | item 18, `form` |
| `field-coding`: pointers and sums | item 19 |
| `true` for small letters | item 20 |
| bits put in afterwards | item 19, `.bits` |
| `*size > sizeof text` | item 21 |
| `web-json`: half of `main` | Not now: the Linux lead, question 1 |
| `web::unprocessable()` without a reason | item 24 for what a body says; from inside a handler, question 2 |
| `ask` | item 26 |
| `json::bounded` for all | item 23 |
| a span of a local variable | item 25; the span itself still compiles |
| a kept `std::string_view` | **in part:** `std::string` needs no care. A kept view is not noticed: nothing in C++ can see it |

## Not now

- **`json`:** a tree for JSON of unknown shape; comments in a file; enumerations by their
  names; types that contain themselves, whose depth the text would choose; a text that
  comes in pieces, since the reader needs all of it; a file by its name, as portable code
  names no operating system.
- **`uri`:** a builder for a host from what a person typed; names with letters outside
  ASCII (IDNA); the WHATWG parser itself. Who must read as a browser does takes ada, and
  the guide says so.
- **`field-coding`:** a constant header without counting its size twice. `needed()` does
  it in a lambda.
- **`web-json`:** what is in the questions; a member's own `check()` asked by the library,
  with the pointer to it; a list as the whole body.
- **What the second readers wished for** (2026-12-25), each in its guide's "Where it
  stands": `json::room<plan, 512>`, memory of the size that `most_memory` says; a
  `uri::site` for `home`, checked once at the start; `uri::with_host` and
  `uri::without_fragment`.

**Questions to the Linux lead,** whose files these are:

1. May `web::run` become a library that a program outside this repository can link, and
   listen to this machine only, unless told otherwise? The target's `main` would be
   `return web::run<house_api>(house{});`.
2. May `web::result` take an outcome that an adapter writes, as `body_writer` is for
   values? Then a handler can `return web::problem{"the room is locked", "/name"}` with
   409, declared like `not_found_t`. `web-json` has the writer.
3. `web::testing::ask` is in `web-json`, as it sends JSON. Do you want it in `web`, with a
   form that awaits a coroutine table?
4. `body_parameter::read` would answer 503 for a `std::bad_alloc`, and the router counts
   it under `refused`. Is that the right count?

## Consequences

- There are two ways to describe a struct, and the guide has to say when to take which:
  `members` for a program's own files, `fields` for an answer that others read.
- `members` reads the names out of the text that a compiler gives for a function's
  signature, as glaze does. Another compiler version may write it otherwise; a
  `static_assert` on a struct of the library's own then stops the build with that reason.
  When compilers have reflection, the names come from there and no program changes.
- `same_origin` can say no where a browser says yes, never the other way round.
- Revisit item 9 if a server of ours takes lists from strangers whose factor is over 100.

## Evidence

Scratch programs of 2026-12-25, not library code, with g++-14 and clang++-20, on a machine
with other work (load 6 to 9), so the times only indicate:

- **`members`**: names, the count of members and `or_default` were right with both
  compilers for structs of 1 to 8 members with texts, lists, maps, optionals, `bounded`,
  `std::array` and `std::vector<bool>`, also in an unnamed namespace. 20 structs of 8
  members, `-fsyntax-only`:

  | | includes alone | with `fields` | with `members` |
  |---|---|---|---|
  | GCC | 0.4 s | 1.2 to 1.3 s | 0.9 s |
  | Clang | 0.7 s | 1.9 to 2.0 s | 1.7 s |

  `fields` was checked with `readable`, `members` by comparing each name, so the two did
  not do the same work; it shows that `members` is not slow. A name has to be copied out of
  the signature's text, or that whole text is in the program (seen with both). Clang warns
  of the object that is never defined; the header has to silence it.
- **Item 4**: the shapes tell `std::string`, `std::vector`, `std::map`, `std::pmr::string`
  and `std::pmr::vector` apart, and refuse `std::vector<char>` as a text and
  `std::unordered_map`, in a header that includes none of them.
- **Item 9's factors** are measured, by a program that counts what `operator new` is asked
  for. `json_memory_test` holds each kind of container to `most_memory`, with texts that
  take most.
- **The table of browsers** was tried on 2026-12-25 in Microsoft Edge 159 (Chromium 159)
  on Windows, headless: 39 links, `new URL(link, home)`. One row was wrong as the
  standards had it, `\\evil.example`; `resolve_same_origin` refuses it all the same.
  `uri_browser_test` keeps the table and is skipped where there is no browser;
  `uri_origin_test` holds the library to the same file.
- **`hello_web`,** which reads and writes JSON with `web-json` and uses none of the new
  calls, against `be16c33d3`: on `kvm-x86_64` its code is 48 bytes smaller, on
  `qemu-aarch64` the same, and its constants 16 bytes larger on both. The one function
  that differs is `write_problem`, which writes the 400. The 422 and the 503 have a source
  file of their own, or the 400 would have cost 608 bytes more. `integer.hpp`,
  `huffman.hpp`, `hpack` and `qpack` are not edited at all, so there is nothing to count
  with `insn.py`.
- **The fuzzer** found one mistake of the build: `each` could go down one level less than
  `read_at` of the whole list.
