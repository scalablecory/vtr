# 0290: A page is made from pieces of HTML that escape what is put into them

- Status: proposed
- Date: 2026-12-29
- Phase: 12r (batch 4)
- Governs: `libraries/net/web/`

## Context

A handler can answer with a finished page (`web::html`), and with JSON. A page that shows
what a stranger has written has to be put together by hand, and nothing escapes it. The
benchmark suite asks for such a page (`/fortunes`, `benchmarks/suite/techempower.md`), as
most sites do. ASP.NET Core has Razor for it, Tokio's server takes askama.

This is an agent's proposal. The owner has asked for the benchmark's scenarios, not for a
template.

## Alternatives

- **A template language with loops, conditions and inheritance,** as Razor and askama
  are. A second language with a compiler of its own, for what C++ says already.
- **A tree of elements in C++** (`tr(td(id), td(message))`). Right by construction, but a
  person cannot paste HTML into it, and the compiler works for each element.
- **An `escape()` to call by hand.** Whoever forgets it once has the hole, and it is the
  wrong answer in an address.
- **`charconv::format_to` with an escaping argument.** It knows nothing of where in the
  HTML an argument stands, which decides what is right there.

## Decision

- **1. A piece** is a literal of HTML that the compiler reads. `{name}` in it is a member
  of the struct that is given with it, as in `postgres`' rows:

  ```cpp
  struct fortune { int id; std::string_view message; };

  web::page fortunes(std::span<const fortune> all, http::response& answer) {
    web::page out(answer);
    out.add<"<!DOCTYPE html><html><body><h1>Fortunes</h1>">();
    if (all.empty())
      out.add<"<p>There are none today.</p>">();
    else
      out.add<"<table>">();
    for (const fortune& each : all)
      out.add<"<tr><td><a href=\"/fortunes/{id}\">{id}</a></td><td>{message}</td></tr>">(each);
    if (!all.empty())
      out.add<"</table>">();
    out.add<"</body></html>">();
    return out;
  }
  ```

  Loops and conditions are the program's. A page is a handler's result, 200 and
  `text/html; charset=utf-8`. It is written once, into the buffers that go to the
  connection (`http::response::write`), and not copied again; `web::page` itself holds the
  response and whether there was room.
- **2. A layout** is a function that takes what goes inside:

  ```cpp
  struct head { std::string_view title; };

  web::page in_our_layout(http::response& answer, const head& top, auto inside) {
    web::page out(answer);
    out.add<"<!DOCTYPE html><html><head><title>{title}</title></head><body>">(top);
    inside(out);
    out.add<"</body></html>">();
    return out;
  }
  ```
- **3. What is put in is escaped by the place where it stands.** There is no way to ask
  for less.

  | Place | A number | A text |
  |---|---|---|
  | between tags, `<title>` and `<textarea>` included | its digits | `& < > " '` escaped |
  | in an attribute with quotes, except those below | its digits | the same |
  | in an address (`href`, `src`, `action`, `formaction`), behind a `/` of its path, its `?` or its `#` | its digits | percent-encoded as one segment or value, so a `/`, `?`, `&` or `#` in it is a part of the word |
  | the whole address | does not compile | does not compile |
  | an address before its path (`https://{host}/`, `//{host}`) | does not compile | does not compile |
  | in a tag's or an attribute's name, an attribute without quotes, `on...`, `style`, `srcset`, `srcdoc`, a comment, `<script>`, `<style>` | does not compile | does not compile |

  The compiler's message names the place and what to write there: for a script, a
  `data-` attribute that the script reads.
- **4. A `bool` switches an attribute** of which it is the whole value, so that a form's
  tag is written once: `<input type="checkbox" checked="{done}">` has `checked=""` when
  `done` is true, and no such attribute when it is false. That holds for the attributes
  that HTML calls boolean (`checked`, `selected`, `disabled`, `required`, `readonly`,
  `multiple`, `hidden`, `open`, `autofocus`). In `aria-...` and `data-...` it is `true` or
  `false`. Anywhere else a `bool` does not compile, nor does another type in a boolean
  attribute, where even the text `false` would mean yes.
- **5. A word that is `.` or `..`** cannot be a segment: a browser goes up a folder, also
  for `%2E%2E`. It is left out there, so that the link leads to the list and not
  elsewhere, and one bad row does not end the page.
- **6. Each piece begins and ends between tags.** One that ends within a tag, a comment,
  a `<script>` or an attribute does not compile. So the compiler knows the place of each
  `{name}` from the piece alone. An element may begin in one piece and end in another; it
  is not checked that it ends.
- **7. A brace** in the text is written twice (`{{`). A name that the struct does not
  have does not compile.
- **8. No memory:** `add` goes on without a word and the page is answered with 500, as
  `web::html` is. A page that is cut off is never sent as a whole one.
- **9. A header of its own** (`web/page.hpp`): a program without it has none of it.

What the build added or did otherwise, and why:

- **Item 5 otherwise.** A segment that is `..`, `.` or empty is written as `.`, the folder
  that it stands in, and not left out: with an empty first word `/{a}/{b}` would be `//b`,
  whose `b` is a site. Two values, or a value and dots alone, in one segment do not
  compile, since together they can be `..`.
  What a visitor sees: the link is there, and the browser shortens its path before it
  asks: `/./b` is `/b`, and `/users/.` is `/users/`. So it leads to the folder, or to
  whatever page has the shorter path, often a 404; never to another site, nor above the
  folder. The compiler cannot refuse it, since the value is known only when the page is
  made. An empty `href` was the other choice, and is worse: it leads to the page that the
  visitor is on, so nothing seems to happen, and the literal part of the address would be
  gone too. A program that can have such names leaves the link out by a piece of its own.
- **Items 3 and 4, more names.** The addresses are all attributes that HTML's index gives
  as a URL and those of older pages and of SVG; the boolean ones are the index's.
- **An address** may be relative, `http:`, `https:`, or `mailto:` behind its `?`. With a
  value in it, it has no space, no `\`, no unfinished `%`, and no `&` before its `?`: a
  browser reads such an address otherwise than it stands.
- **Item 6, more.** A `<title>` and a `<textarea>` begin and end in one piece. HTML that a
  browser would mend does not compile. A tag with `http-equiv`, or an SVG animation, takes
  no value: a browser takes orders from it.
- **Where two browsers, or two places, read the same HTML otherwise.** The pieces drawn at
  random for a real browser found two such places. A browser that runs scripts takes what
  is in a `<noscript>` for text and ends it at the first `</noscript`; one that runs none
  reads tags there. So a value may stand in it, as between tags, and a piece where the two
  would find different ends does not compile. A `<script>` or `<style>` in an `<svg>` or a
  `<math>` is read as tags, so there it holds no `<`. The reader knows only the `<svg>` of
  the same piece.
- **Fractions** do not compile; the program chooses the places (`charconv::fixed`).
- **A page that is not returned** is taken out of the response, so a handler can begin one
  and still answer 404. `finish()` ends one where nothing is returned, as in an error
  handler.

What a person writes wrongly, and what becomes of it:

| Written | What happens |
|---|---|
| `{massage}` for `{message}` | does not compile; the message lists the members |
| a text of one's own that holds HTML, given as a member | shown as text, with its `<b>`: visible at the first look. A piece is written for it |
| escaped already by the program | escaped twice: visible |
| `href="{url}"` | does not compile; the message says that a whole address from a stranger can be a script, and that what stands behind a `/` compiles |
| `<input {checked}>` | does not compile; the message shows `checked="{checked}"` |
| `href="/items/{path}"` with `a/b` in it | one segment, `a%2Fb`, and the route says 404. Two members with a `/` between them are right |
| `onclick="buy({id})"` | does not compile, though a number would be safe: the next member is a text |
| `<td>{id}` without `</td>` | compiles; browsers repair it, an unclosed `<table>` is seen |
| `out.add<...>` behind the page's `return` | the page has moved; does not compile where the page is a local that was returned |
| a struct whose text lies in an answer that has gone | copied into the page by `add`, so only the call needs it |
| a run-time text as a piece | does not compile: a piece is a literal |

## Consequences

A visitor writes HTML as it is and cannot forget to escape. Who wants HTML from a stranger
(a comment with bold words) finds no door here: that needs a sanitizer, which is another
library. Nor has a page a link to an address that a stranger typed, until a program needs
one: then a type that checks it. Checks are of the places, not of HTML as a whole.

## Evidence

- The rules by place are those of the WHATWG's HTML standard for the tokenizer's states,
  and of its URL standard for `%2e`. A real browser reads a finished page and is asked for
  a text between tags, a quoted attribute and an address behind its `/`; tests of the
  tokenizer have the other rows.
- Cost, by a probe that is not the library: twelve rows of `/fortunes` (990 bytes) at -O2
  on a Ryzen 9 5950X with other programs running (load 14). A shape, not a speed.

  | One piece with a number and a text | GCC 14 | Clang 20 |
  |---|---|---|
  | A call for each part, as by hand | 107 bytes; 716 and 805 ns for the twelve | 101 bytes; 618 and 624 ns |
  | One loop over a table | 92 bytes and a table of 72; 773 and 803 ns | 51 bytes and 72; 691 and 712 ns |
  | Shared by all pieces: a text, an escaped text, a number | 1,113 bytes | 673 bytes |

  So `add` makes the calls that a person would write, and costs what those cost: some 100
  bytes for such a piece and its literals. The table saves nothing for a piece this short.
  When the library is there, the same page by hand and by pieces is a benchmark of it,
  and pieces that need more code than by hand are a defect.
