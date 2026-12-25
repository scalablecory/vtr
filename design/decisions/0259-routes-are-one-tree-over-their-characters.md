# 0259: Routes are one tree over their characters

- Status: proposed
- Date: 2026-12-25
- Phase: 12i
- Governs: `libraries/net/web/include/vtr/web/detail/match.hpp`,
  `libraries/net/web/include/vtr/web/detail/table.hpp`

## Context

The owner (2026-12-25), on the router's trie: "i think it should treat it more as a string
than a URL that it needs to split by path. i want it to be extremely efficient, at compile
time." Today the tree has one level per path segment. A request searches the path for '%',
then for each '/', and compares a segment with its candidates one after another. In an
image each of those searches is a call to a loop over bytes.

What a table accepts and answers does not change (decision 0101 items 2 to 9), and neither
does anything an application writes or sees.

## Alternatives

Five prototypes and a dispatcher written by hand for hello-web's table. A is today's.

- **B. Radix tree, escapes apart.** Compare the text that the candidates share, switch on
  the next byte. A path with '%' that did not match goes to a second, table-driven
  matcher.
- **C. Best byte.** As B, but switch on whichever byte or length tells most candidates
  apart, and compare the whole text once at the end.
- **D. Paths without captures first**, by C, then the others. **E** is D with a hash.
- **F. Radix tree that reads escapes where it meets them.** '%' is one more value of the
  byte switched on; text that is not equal byte for byte is compared again as it decodes.
  There is no second matcher, and a path without '%' that matches pays no test for it.

Instructions for one match, the empty loop taken off (Clang 20, callgrind):

| Table, requests | A today | B | C | D | E | F | by hand |
|---|---|---|---|---|---|---|---|
| hello, 18 routes, hits | 217 | 81 | 81 | 88 | 97 | 105 | 44 |
| the same as in an image | 343 | 81 | 81 | 88 | 97 | 105 | 44 |
| `web_bench`, 14, hits | 237 | 113 | 113 | 122 | 129 | 145 | |
| shop, 50, hits | 447 | 152 | 144 | 143 | 153 | 234 | |
| github, 200, hits | 518 | 287 | 270 | 298 | 309 | 385 | |
| the same as in an image | 917 | 287 | 270 | 298 | 309 | 385 | |
| hello, 404 at the first byte | 284 | 134 | 134 | 151 | 159 | 78 | 74 |
| hello, 404 at the last byte | 286 | 150 | 150 | 157 | 161 | 210 | 75 |
| hello, 405 | 226 | 144 | 144 | 153 | 162 | 101 | 39 |
| hello, long paths | 351 | 2,307 | 2,307 | 2,312 | 2,326 | 118 | 485 |
| hello, escaped paths | 796 | 1,012 | 1,012 | 1,023 | 1,031 | 302 | 244 |
| github, long paths | 627 | 940 | 921 | 949 | 961 | 1,039 | |
| github, escaped paths | 1,263 | 2,619 | 2,626 | 2,642 | 2,648 | 539 | |
| mispredicted, hello, hits | 1.86 | 1.28 | 1.27 | 1.39 | 1.14 | 1.33 | 1.30 |
| mispredicted, github, hits | 7.03 | 5.03 | 4.57 | 6.00 | 5.63 | 4.93 | |
| `.text` + `.rodata`, hello_minimal, x86-64 | 0 | | +1,472 | | | -368 | |
| the same, AArch64 | 0 | | +1,756 | | | -308 | |
| the same, hello_web, x86-64 | 0 | | -48 | | | -144 | |
| the same, AArch64 | 0 | | 0 | | | -96 | |
| compile hello, Clang / GCC, s | 1.21 / 1.01 | 1.27 / 0.98 | 1.27 / 1.00 | 1.23 / 1.03 | 1.34 / 0.95 | 1.35 / 0.95 | 1.07 / 0.79 |
| compile shop, s | 1.72 / 1.34 | 1.88 / 1.59 | 1.82 / 1.68 | 1.86 / 1.64 | 1.88 / 1.68 | 1.92 / 1.79 | |
| compile github, s | 4.28 / 4.44 | 5.17 / 4.79 | 5.01 / 4.89 | 5.05 / 4.84 | 5.60 / 4.93 | 5.20 / 5.66 | |
| compile github, MiB | 247 / 358 | 257 / 380 | 255 / 378 | 255 / 379 | 255 / 379 | 262 / 384 | |
| `.text` of github, KB | 28.0 / 40.5 | 42.2 / 48.1 | 42.1 / 48.2 | 42.5 / 47.8 | 43.2 / 48.3 | 49.5 / 53.5 | |

B to E look for the '%' of an unmatched path with a small byte loop, to save image bytes;
with a word at a time C's long hello path is 516 instead of 2,307, and its 404 at the
first byte 101, for about 160 bytes more. AArch64's sections are rounded to pages: by
symbols, hello_web changes by -90 bytes with C and by +72 with F.

Through the whole router (`web_bench`, 14 routes, 38 requests in turn) C and F are level:
879 instructions today, 785 with C (before its byte loop) and 791 with F.

## Decision

Proposed: **F**.

- **1. The tree**: the compiler makes one tree over the characters of all paths, in which
  a '/' is a character like the others. A node compares the text that all its routes share
  (whole words, never read past the path's end), switches on the next byte, or takes a
  capture. Literals come before captures and a refusal falls through, as today.
- **2. Escapes**: they are read where they occur, by the same tree. Matching never
  searches the path for '%' beforehand.
- **3. The check for overlapping routes** walks this tree instead of comparing every route
  with every other, with the same words in its errors.

Why F and not C, which needs 25 to 115 fewer instructions for a hit: through the router
the two are level; F alone makes the table of one route smaller than today, where C adds
1.4 to 1.8 KB; it has one matcher to test instead of two; and escaped, unknown and refused
paths, which a stranger can send at will, mostly cost less. If the match itself is to be
the fastest, C is the choice.

How to draw it: a line for each shared text, a fork where the next character differs, a
hole for a capture, a route at each end.

```
/ ─┬─ (end)              GET /
   ├─ items ─┬─ (end)    POST /items
   │         └─ /{id}    GET /items/{id}
   ├─ log ───┬─ (end)    GET /log
   │         └─ .js      GET /log.js
   └─ n ─────┬─ ow       GET /now
             └─ tp       GET /ntp
```

## Consequences

- **The gain is small in a whole request.** On hello-web's table a hit saves 112
  instructions hosted and 238 in an image; parsing a browser's request head alone takes
  about 5,620. That is 2% and 4% of the parse, and less of the request.
- Given up: long paths in a table of 200 routes cost 1,039 instructions instead of 627 on
  a host (in an image 1,039 instead of 3,866). A table of 200 routes has 77% more code
  with Clang and 32% more with GCC, and takes 0.9 to 1.2 s longer to compile. The code
  grows because branches are inlined; building it sets a limit there first.
- By hand is still less than half of F on hello's table: such code knows that only one
  route has a capture and tests the method after the whole path.
- A table of 200 routes does not compile with Clang today at its default limit of
  constant-evaluation steps (1,048,576): the overlap check exceeds it. A prototype
  of item 3's check, walking today's segment tree, took between 10,000 and 50,000 steps on
  the same table; over the new tree it is not written yet.
- Outside the two headers: in `libraries/net/web/include/vtr/web/router.hpp` the match
  state is no longer cleared for each request (line 509) and the search for '%' goes (line
  525). `libraries/net/web/include/vtr/web/detail/allow.hpp` reads the segment tree's
  nodes to find which routes share an end; it reads the new tree's instead.
- **Body routes matched twice** (WR-N13): the first of the two passes, `POST /items` in a
  table of 16 routes with everything `dispatch` does before it knows that a body is
  wanted, costs 267 instructions today and 170 with F. The second match stays necessary
  but is about 3% of a head's parse. Removing it means keeping the match state across the
  body's await; that is not worth a larger frame on these numbers.

## Evidence

2026-12-25, prototypes kept out of the tree. Unit figures: one file with the table and its
handlers; "as in an image" is the same file with `-fno-builtin` and the images' own memory
functions. Image bytes: `footprint.py diff` on kvm-x86_64 and qemu-aarch64 with the
prototype behind the real router, for C and F only. Mispredictions are callgrind's
simulated predictor on random orders, not the processor's; no wall times were taken.
Compile figures are one run on a shared machine: differences under 0.1 s mean nothing.

Every prototype gave the same route, captures, Allow and status as today's matcher and as
the reference matcher of `web_match_fuzz`, under ASan and UBSan: 1,322,736 generated
requests over the four tables, and 60 s of libFuzzer each on hello (3,131,736 runs) and
github (473,822). `web`'s tests for matching, binding, predicates, coroutines and pulled
bodies passed with C (matching only after its last change) and with F behind the router,
on linux-clang only.
