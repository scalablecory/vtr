# 0259: Routes are told apart by length, then compared once

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-25)
- Date: 2026-12-25
- Phase: 12i
- Governs: `libraries/net/web/`, `examples/website/`

## Context

The owner (2026-12-25), on the router's trie: "i think it should treat it more as a string
than a URL that it needs to split by path. i want it to be extremely efficient, at compile
time." Later that day: "look for ways to do it that aren't a trie too. one might need to
switch() on the path's length and only test a few bytes to disambiguate, then validate by
comparing the full string. not sure how that works with variable-length items, maybe they
get separated into sections. just an idea, i expect you to find the best."

The tree before this decision had one level per path segment. A request searched the path
for '%', then for each '/', and compared each segment with its candidates one after
another. What a table accepts and answers does not change (decision 0101 items 2 to 9),
and neither does anything an application writes or sees.

The conditions for the choice, in this order: hits as fast as they can be; paths with
escapes pay for escapes; the same answers; no kind of path slower than before; the size of
the code stated.

## Alternatives

- **A** is the tree by segments as it was.
- **B**, a radix tree: compare the text that the candidates share, switch on the next
  byte. **C**: switch on the byte or length that tells most candidates apart, compare once
  at the end. **D**: C for the routes without captures, then for the others. **E**: D with
  a hash. These four leave a path with '%' to a second matcher.
- **F**, a radix tree that reads escapes in place, with one matcher. **G**: F with every
  step a tail call.
- **H**, the owner's idea: fixed routes first, by the length and then the bytes that
  differ, with one comparison of the whole path; the others in sections between captures.
  **H-byte** may choose a byte before the length, **H-hash** uses a multiplied hash of
  length and bytes, **H-mixed** does not take the fixed routes first.
- **By hand**: a dispatcher written for hello-web's table.

Instructions for a request that finds its route (callgrind, the empty loop taken off). The
tables: hello-web's 18 routes, the 14 of `web_bench`, a shop's API with 50, GitHub's with
200. All rows but the last are the prototypes that were compared; the last is the code in
the tree.

| | hello Clang | GCC | web_bench Clang | GCC | shop Clang | GCC | github Clang | GCC |
|---|---|---|---|---|---|---|---|---|
| A before | 217 | 202 | 237 | 233 | 447 | 452 | 518 | 453 |
| B | 81 | 85 | 113 | 123 | 152 | 159 | 287 | 317 |
| C | 81 | 81 | 113 | 123 | 144 | 151 | 270 | 304 |
| D | 88 | 60 | 122 | 116 | 143 | 124 | 298 | 325 |
| E | 97 | 84 | 129 | 121 | 153 | 148 | 309 | 338 |
| F | 105 | 85 | 145 | 141 | 234 | 210 | 385 | 374 |
| G | 73 | 73 | 114 | 120 | 163 | 181 | 260 | 279 |
| **H** | **65** | **69** | **88** | **94** | **100** | **120** | **250** | **278** |
| H-byte | 65 | 69 | 90 | 97 | 100 | 120 | 252 | 295 |
| H-hash | 73 | 72 | 97 | 103 | 110 | 130 | 264 | 308 |
| H-mixed | 69 | 70 | 92 | 116 | 115 | 134 | 247 | 278 |
| by hand | 44 | 38 | | | | | | |
| **H as built** | **65** | **67** | **87** | **90** | **100** | **114** | **254** | **293** |

The same requests in time, in an order that the processor cannot predict: nanoseconds for
a request, and mispredicted branches by the processor's own counter. These are the
prototypes; the times of the code in the tree are under "Consequences".

| | hello Clang | GCC | web_bench Clang | GCC | shop Clang | GCC | github Clang | GCC |
|---|---|---|---|---|---|---|---|---|
| A before | 19.1 | 23.1 | 20.7 | 26.8 | 43.6 | 45.1 | 61.3 | 57.3 |
| C | 10.0 | 9.9 | 11.7 | 11.7 | 20.2 | 17.3 | 33.5 | 31.6 |
| D | 11.1 | 9.1 | 13.0 | 11.3 | 19.1 | 15.3 | 38.0 | 36.8 |
| **H** | **9.5** | **9.9** | **11.0** | **11.4** | **15.0** | **15.6** | **33.1** | **34.7** |
| H, its code cut | 9.5 | 9.7 | | | 14.8 | 15.6 | 32.2 | 33.5 |
| H-byte | 9.4 | 9.7 | 12.5 | 11.9 | 15.1 | 15.5 | 37.6 | 38.8 |
| H-hash | 10.7 | 10.7 | 13.2 | 13.6 | 16.6 | 17.1 | 39.6 | 39.9 |
| H-mixed | 9.9 | 10.7 | 11.6 | 12.7 | 16.5 | 17.4 | 33.2 | 34.6 |
| by hand | 8.0 | 7.5 | | | | | | |
| mispredicted, A | 1.29 | 1.28 | 1.29 | 1.36 | 2.53 | 2.21 | 3.60 | 3.33 |
| mispredicted, H | 1.18 | 1.22 | 1.33 | 1.54 | 1.94 | 1.89 | 2.86 | 2.88 |

Hits by themselves through the real router, with the head's fields, the handler's call and
the response's head: instructions, then nanoseconds.

| | hello Clang | GCC | web_bench Clang | GCC | shop Clang | GCC | github Clang | GCC |
|---|---|---|---|---|---|---|---|---|
| A before | 479 | 482 | 526 | 531 | 742 | 748 | 917 | 866 |
| H | 323 | 355 | 380 | 402 | 397 | 423 | 651 | 692 |
| A before, ns | 35.6 | 48.9 | 37.0 | 53.6 | 64.8 | 73.9 | 102.1 | 102.4 |
| D, ns | 28.2 | 37.8 | 31.8 | 41.1 | 40.8 | 48.2 | 75.4 | 81.9 |
| H, ns | 25.6 | 36.4 | 28.9 | 38.4 | 33.9 | 43.4 | 70.2 | 74.5 |
| H, its code cut, ns | 25.4 | 36.6 | | | 34.0 | 43.6 | 67.2 | 74.0 |

Dropped, with the reason:

- The method in the key: each request would pay for it, while the route found compares GET
  in a few predicted instructions, and a 405 needs all methods of the path anyway.
- One last `switch` on the number of the route found: about 20 instructions and one
  misprediction more than going to the route from where it was found.
- Several candidates compared at once by masked words: after the length, hello-web's table
  has at most three candidates left, and one byte settles them. Comparing two or three of
  one length in turn, whole, was built: within 3 instructions of H on every table, so not
  worth its code.
- Another method for some tables: H is the best or within 10% of it on every table, by
  time.

Elsewhere, from memory and not checked here: gperf hashes length and a few bytes,
compilers turn a `switch` over strings into length, byte and one comparison, and fast
routers use radix trees. H takes the second for whole paths and the third's shared text
for the rest.

## Decision

**H**.

| Part | What it does |
|---|---|
| Fixed routes | switch on the path's length; where several have it, on the byte that tells most of them apart; then compare the whole path once, by words, never past its end |
| Routes with captures | the same steps on the text up to the first capture, then the capture up to the next '/', then the next section |
| A miss | goes on to the next alternative, which the compiler knows; nothing is searched again |
| The method | compared as text at the route found, not turned into a number for each request |
| A path without '%' | a fixed route pays no test for escapes; a capture of text sees a '%' in the search for its end; a catch-all searches its rest for one; a miss searches the whole path |
| A path with '%' | when nothing takes it as it stands, or a capture is to take a '%' and any other way was tried before that capture, here or at a segment before, it is decoded into a small copy on the stack and walked again by the same code |

- **1. One matcher.** The decoded copy is cut where no route's text can still match, so
  its size is known from the table. Captures are taken from the request as it was sent,
  and a number is checked there again: "%34%32" is still no number.
- **2. Literals before captures** and falling through after a refusal, as before: a route
  whose path another may also take goes on after a refusal; any other answers at once.
- **3. The check for overlapping routes** goes down the ordered routes and passes over all
  that share a segment which cannot match. Same conflicts, same words.
- **4. A limit on inlining.** The search for a capture's end is copied to where it is used
  up to 24 times in a table; above that all share one function.

Why H: on hits it needs the fewest instructions on every table with Clang (H-mixed is 3
below it on github, where the two are level in time), and there it is also first in time
or within 0.1 ns. With GCC others are close or ahead when measured bare: D by 0.8 ns on
hello and 0.3 on shop, C by 3 ns on github. GCC folds all of D into its one caller there;
in the real router H beats D on every table with both compilers (C was not timed there).
H-mixed mispredicts a little less on the larger tables, but is level in time on github and
5 to 12% slower elsewhere.

Where the 47 instructions of `GET /metrics` go (Clang): the switch on the length 7, the
comparison of the path 3, the method 11, writing the answer 3, the state that captures and
refusals need 8, the call, its arguments and its frame 13, testing the result 2. The first
four are the match itself. By hand has no state to fill.

Almost all of the gain is the structure's. The tree by segments with H's state and method
comparison costs 213 instead of 217 with Clang and 178 instead of 202 with GCC on hello;
430 instead of 453 on github.

### For the website

The compiler sorts the routes by the length of their paths. A request jumps to its length,
looks at one byte if several routes have that length, and compares the whole path once.
Only if no fixed route has the path does the router look at routes with a capture: it
compares the text in front, takes the capture, and goes on behind it.

A part of hello-web's table (8 of its 18 routes):

```
length of the path
├─  4 ── byte 3 ─┬─ 'g' ── is it "/log"?         GET /log
│                ├─ 'p' ── is it "/ntp"?         GET /ntp
│                └─ 'w' ── is it "/now"?         GET /now
├─  6 ─────────────────── is it "/items"?       POST /items
├─  8 ─────────────────── is it "/metrics"?     GET /metrics
├─ 10 ── byte 1 ─┬─ 's' ── is it "/stability"?   GET /stability
│                └─ 't' ── is it "/theme.css"?   GET /theme.css
└─ none of these ──────── "/items/" + digits    GET /items/{id}
```

## Consequences

- **What it is worth.** Through the router a hit on hello-web's table takes 26 ns instead
  of 36 with Clang. In a whole request that is little: parsing a browser's request head
  alone takes about 5,620 instructions, and H saves 156 of the router's 479.
- **In an image** the gain is larger, because the byte searches of the tree by segments
  are calls to simple loops there: a hit takes 65 instructions instead of 343 on hello,
  243 instead of 917 on github. A word is loaded with the compiler's builtin for this
  reason: `std::memcpy` is a call for each word in a freestanding build, which made
  it 146.
- **No kind of path needs more instructions than before**, on any table or compiler: early
  and late hits, 404 at the first or last byte, 405, long and escaped paths, hosted and as
  in an image. The closest are escaped paths of the larger tables, on github 1,105 instead
  of 1,263 with Clang and 1,065 instead of 1,299 with GCC.
- **The times of the code in the tree**, the matcher alone, before and after, ns a request
  less the empty loop:

  | Requests | hello | web_bench | shop | github |
  |---|---|---|---|---|
  | hits, random order, Clang | 18.9, 9.4 | 20.5, 11.2 | 43.2, 14.5 | 61.3, 32.0 |
  | hits, random order, GCC | 22.9, 9.6 | 26.4, 11.3 | 45.0, 15.2 | 56.6, 33.7 |
  | one path repeated, Clang | 10.8, 2.5 | 21.2, 4.4 | 28.9, 5.5 | 15.3, 7.5 |
  | one path repeated, GCC | 15.0, 2.8 | 24.7, 5.1 | 30.4, 6.1 | 19.7, 7.5 |
  | hits and refusals, Clang | 20.7, 10.7 | 21.4, 12.0 | 42.2, 15.9 | 61.3, 33.2 |
  | hits and refusals, GCC | 24.0, 10.8 | 27.6, 12.2 | 45.4, 17.0 | 56.3, 34.5 |
  | escaped paths, Clang | 41.2, 23.1 | 32.6, 32.4 | 65.0, 54.8 | 93.2, 96.1 |
  | escaped paths, GCC | 56.0, 22.5 | 40.5, 27.1 | 79.4, 44.5 | 103.0, 81.9 |

  Only escaped paths with Clang come close to the time before: level on web_bench, and 3%
  above it on github, where the fewer instructions go with more mispredicted branches (4.7
  instead of 3.9 a request). 3% is about what two runs of unchanged code differ by, and the
  prototype was 1% below: it is not shown to be slower, nor faster. Through the whole
  router `web_bench` takes 41.3 ns a request instead of 49.7 (Clang).
- **Images**, `.text` and `.rodata` together: hello_web -448 bytes on x86-64 and -160 on
  AArch64. hello_minimal, with two routes, one of them with a capture, grows by 976 and
  1,740 bytes (by symbols 832 and 1,010), 0.3% and 0.7% of its `.text`. **That misses the
  condition that the smallest tables cost no more than before.** By symbols on x86-64:

  | hello_minimal, x86-64 | Bytes |
  |---|---|
  | the match: the walk 150, the capture 149, its route found 289 | +588 |
  | escapes: decoding 187 and 97, the captures taken from the request 172 and 50, the test for '%' 53 | +559 |
  | `uri::decodes_to`, which compared a segment with escapes | -309 |
  | the callers in `http`, and the texts of the capture's pattern | -6 |

  The part for escapes hardly depends on the number of routes, so a small table pays it
  like a large one, while hello-web's 18 routes win it back in the match. Keeping the walk
  in one function for the path and its copy gave nothing.
- **Large tables**: `.text` of one unit is 36.6 KB instead of 28.0 on github with Clang,
  45.7 instead of 40.5 with GCC; shop 9.9 instead of 8.3, and 12.0 instead of 12.6. The
  limit of item 4 gave the prototype 3.4 KB back on github with Clang for 8 instructions a
  hit, and 7.7 KB with GCC, whose hits then need 11 fewer.
- **Compile time** (`benchmarks/compile_time.py`, before and after on one machine): 200
  routes 7.7 and 7.6 s with Clang, 6.6 and 6.2 s with GCC. A large table is a struct
  derived from `web::routes`, not an alias: every generated function's name carries the
  alias's routes, and 200 of them take 16 s with Clang and 26 s with GCC, before this
  decision too.
- **Clang compiles 200 routes at its default limit.** The overlap check before needed
  1,138,000 constant-evaluation steps there and the limit is 1,048,576. The new one stays
  under 192,000, which another part of the table needs anyway. `web_large_table_test`
  holds it.
- Hits of the variant that kept a second matcher for escapes were faster on github (30.4
  and 31.8 ns against 33.1 and 34.7), but its escaped paths took 153 and 163 ns against
  97 and 106 before.
- **The router**: `libraries/net/web/include/vtr/web/router.hpp` no longer clears the
  match state for each request, no longer searches the path for '%', and asks whether a
  method is unknown (501) only after no route took the request. A route that takes one
  names its method, so the answers are the same; the test "web: a method no route names
  and no standard defines is 501, whatever the target" in `web_test` holds it.
- **Which routes share a path** is the overlap check's by-product: a route of such a path
  goes on after a refusal, and `libraries/net/web/include/vtr/web/detail/allow.hpp` makes
  the `Allow` of any other a constant.
- **Body routes matched twice** (WR-N13): the first pass costs 130 instructions with both
  compilers instead of 267 (Clang) and 274 (GCC), measured on `POST /items` of 16 of
  hello-web's routes. The second match stays: keeping what the first one found would
  put it in the coroutine's frame, for every body route, to save 2% of a head's parse.

## Evidence

2026-12-25. **The code in the tree** was compared with the matcher before it, while both
were there, and with the reference matcher of `web_match_fuzz`: the same route, captures,
Allow and status for 1,322,736 generated requests over the four tables, under ASan and
UBSan, and for 60 s of libFuzzer each on hello (4,683,228 runs), shop (2,202,571) and
github (680,216); after the last changes to it (two redundant tests removed), the
generated requests agreed on hello, web_bench, shop and github. `web_match_fuzz` ran 60 s
(3,908,282 runs), clean. The overlap check gave the same first conflict as before on 240
random tables, and 1,000,000 more agreed with a comparison of the routes two by two; that
comparison found a fault first: a catch-all above two texts was not seen to share the
second text's paths, so a refusal there would not have gone on to the catch-all. The tests
are `web_match_test`, `web_large_table_test` and `web_match_qemu`, which runs the first
one's paths in an image on x86-64, AArch64, a Cortex-M and riscv32. Image bytes:
`footprint.py diff` on kvm-x86_64 and qemu-aarch64.

**A fault that this comparison did not find.** A fresh reader found it before the code was
published. The walk over the copy was asked for only where a text stood beside the capture
that takes the '%', or beside one before it. With GET `/docs/{name}/edit` and GET
`/docs/{path...}`, the request `/docs/a/%65dit` went to the catch-all, so an escape went
round whatever access rules the first route has; with other methods or predicates it got
the wrong refusal. The four tables compared all have a fixed route, and in such a table
every capture has a text tried before it: the 1.3 million requests could not show it. The
rule is now the simpler one in the table above, and costs those four tables nothing
(instructions and `.text` are the same to the digit). `web_match_tables_test` compares 40
tables drawn at random with a reference; with the fault put back it fails on 3 of them.
Another 480 tables, from nine other seeds, agreed, as did 160 drawn by the reader's
generator, 40,000 requests each.

**The times of the code in the tree** are of 2026-12-25, both matchers built from the
tree's headers (before: commit 97e2093e9) into one harness: median of 5 rounds, each the
median of 31 passes over 65,536 requests, on one core of an AMD Ryzen 9 5950X under WSL2,
under the measurement lock at a load of 0.94 to 0.96.

**The comparison of the candidates** used prototypes kept out of the tree. Instructions:
callgrind over random orders of requests; "as in an image" is the same file with
`-fno-builtin` and the images' memory functions. Times and counters: one core of a quiet
machine (load 2 to 5), median of 3 rounds of 31 passes over 65,536 requests drawn at
random. The candidates were timed together, before H's code was cut to its present size;
the rows "its code cut" are a second run without `web_bench`. The cut changes paths with
escapes, and hits on github only (243 to 250 instructions with Clang, 290 to 278 with
GCC). H-byte, H-hash and H-mixed were measured in the earlier form only. Compile figures
are from a shared machine.
