# 0259: Routes are told apart by length, then compared once

- Status: proposed
- Date: 2026-12-25
- Phase: 12i
- Governs: `libraries/net/web/include/vtr/web/detail/match.hpp`,
  `libraries/net/web/include/vtr/web/detail/table.hpp`

## Context

The owner (2026-12-25), on the router's trie: "i think it should treat it more as a string
than a URL that it needs to split by path. i want it to be extremely efficient, at compile
time." Later that day: "look for ways to do it that aren't a trie too. one might need to
switch() on the path's length and only test a few bytes to disambiguate, then validate by
comparing the full string. not sure how that works with variable-length items, maybe they
get separated into sections. just an idea, i expect you to find the best."

Today the tree has one level per path segment. A request searches the path for '%', then
for each '/', and compares each segment with its candidates one after another. What a
table accepts and answers does not change (decision 0101 items 2 to 9), and neither does
anything an application writes or sees.

The conditions for the choice, in this order: hits as fast as they can be; paths with
escapes pay for escapes; the same answers; no kind of path slower than today; the size of
the code stated.

## Alternatives

- **A** is today's tree by segments.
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
200.

| | hello Clang | GCC | web_bench Clang | GCC | shop Clang | GCC | github Clang | GCC |
|---|---|---|---|---|---|---|---|---|
| A today | 217 | 202 | 237 | 233 | 447 | 452 | 518 | 453 |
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

The same requests in time, in an order that the processor cannot predict: nanoseconds for
a request, and mispredicted branches by the processor's own counter.

| | hello Clang | GCC | web_bench Clang | GCC | shop Clang | GCC | github Clang | GCC |
|---|---|---|---|---|---|---|---|---|
| A today | 19.1 | 23.1 | 20.7 | 26.8 | 43.6 | 45.1 | 61.3 | 57.3 |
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
| A today | 479 | 482 | 526 | 531 | 742 | 748 | 917 | 866 |
| H | 323 | 355 | 380 | 402 | 397 | 423 | 651 | 692 |
| A today, ns | 35.6 | 48.9 | 37.0 | 53.6 | 64.8 | 73.9 | 102.1 | 102.4 |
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

Proposed: **H**.

| Part | What it does |
|---|---|
| Fixed routes | switch on the path's length; where several have it, on the byte that tells most of them apart; then compare the whole path once, by words, never past its end |
| Routes with captures | the same steps on the text up to the first capture, then the capture up to the next '/', then the next section |
| A miss | goes on to the next alternative, which the compiler knows; nothing is searched again |
| The method | compared as text at the route found, not turned into a number for each request |
| A path without '%' | pays no test for escapes when it finds its route |
| A path with '%' | when nothing takes it as it stands, it is decoded into a small copy on the stack and walked again by the same code |

- **1. One matcher.** The decoded copy is cut where no route's text can still match, so
  its size is known from the table. Captures are taken from the request as it was sent,
  and a number is checked there again: "%34%32" is still no number.
- **2. Literals before captures** and falling through after a refusal, as today: a route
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

Almost all of the gain is the structure's. Today's tree with H's state and method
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
- **In an image** the gain is larger, because the byte searches of today are calls to
  simple loops there: a hit takes 65 instructions instead of 343 on hello, 246 instead of
  917 on github.
- **No kind of path needs more instructions than today**, on any table or compiler: early
  and late hits, 404 at the first or last byte, 405, long and escaped paths, hosted and as
  in an image. The closest are escaped paths on github with Clang, 1,127 instead of 1,263.
  In time escaped paths are the closest too: with Clang 24 ns instead of 42 on hello, 54
  instead of 67 on shop and 94 instead of 95 on github; with GCC 22, 45 and 88 instead of
  58, 80 and 106. The other kinds were not timed one by one: hits of fixed routes and of
  routes with captures, one path repeated, and a mix of hits and refusals all took less.
- **Images**, `.text` and `.rodata` together: hello_web -384 bytes on x86-64 and -144 on
  AArch64. hello_minimal, with two routes, one of them with a capture, grows by 1,008 and
  1,756 bytes (by symbols 866 and 1,028), 0.4% and 0.7% of its `.text`. **That misses the
  condition that the smallest tables cost no more than today.** By symbols on x86-64:

  | hello_minimal, x86-64 | Bytes |
  |---|---|
  | the match: the walk 150, the capture 158, its route found 289 | +597 |
  | escapes: decoding 197 and 97, the captures taken from the request 175 and 66, the test for '%' 53 | +588 |
  | `uri::decodes_to`, which compared a segment with escapes | -309 |
  | the callers in `http`, and today's text of the capture's pattern | -10 |

  The part for escapes hardly depends on the number of routes, so a small table pays it
  like a large one, while hello-web's 18 routes win it back in the match. Decoding one
  escape was written again (145 bytes to 97, and 112 bytes less `.text` in this image). Keeping the walk in one function for the path and its copy gave nothing.
- **Large tables**: `.text` of one unit is 36.1 KB instead of 28.0 on github with Clang,
  43.0 instead of 40.5 with GCC; shop 9.9 instead of 8.3, and 12.1 instead of 12.6. The
  limit of item 4 gives back 3.4 KB on github with Clang for 8 instructions a hit, and
  7.7 KB with GCC, whose hits then need 11 fewer. On shop it would save 140 to 230 bytes
  and cost GCC 9 instructions.
- **Compile time** of one unit (CPU time, median of three): github 4.6 s instead of 4.3
  with Clang and 4.1 s as today with GCC; shop 1.8 instead of 1.6 and 1.5 instead of 1.3;
  hello 0.1 s more with Clang and under 0.1 with GCC. Memory on github: 262 MiB instead of
  247 with Clang, 343 instead of 360 with GCC. Today's overlap check is not in the new
  figures, the new one is.
- **Clang compiles 200 routes at its default limit.** Today's overlap check needs
  1,138,000 constant-evaluation steps there and the limit is 1,048,576. The new one stays
  under 192,000, which another part of the table needs anyway.
- Hits of the variant that kept a second matcher for escapes were faster on github (30.4
  and 31.8 ns against 33.1 and 34.7), but its escaped paths took 153 and 163 ns against
  today's 97 and 106.
- **The router**: `libraries/net/web/include/vtr/web/router.hpp` no longer clears the
  match state for each request, no longer searches the path for '%', and asks whether a
  method is unknown (501) only after no route took the request. A route that takes one
  names its method, so the answers are the same; the test "web: a method no route names
  and no standard defines is 501, whatever the target" in `web_test` holds it.
  `libraries/net/web/include/vtr/web/detail/allow.hpp` reads the segment tree's nodes to
  find which routes share a path; it reads the new structure's.
- **Body routes matched twice** (WR-N13): the first pass cost 267 instructions today and
  170 with F; not measured again with H. The second match stays necessary and is about 3%
  of a head's parse.

## Evidence

2026-12-25, prototypes kept out of the tree. Instructions: callgrind over random orders of
requests; "as in an image" is the same file with `-fno-builtin` and the images' memory
functions. Times and counters: one core of a quiet machine (load 2 to 5), median of 3
rounds of 31 passes over 65,536 requests drawn at random. The candidates were timed
together, before H's code was cut to its present size; the rows "its code cut" are a
second run without `web_bench`. The cut changes paths with escapes, and hits on github
only (243 to 250 instructions with Clang, 290 to 278 with GCC). H-byte, H-hash and H-mixed
were measured in the earlier form only. After these runs the function that decodes one
escape was written again to save 112 bytes; it gives the same as before for every pair of
bytes. Compile figures are from a shared machine.

H in its last form gave the same route, captures, Allow and status as today's matcher and
the reference matcher of `web_match_fuzz`, under ASan and UBSan: 1,322,736 generated
requests over the four tables, and 60 s of libFuzzer each on hello (1,703,497 runs) and
github (281,698). The new overlap check found the same first conflict as today's on 240
random tables, 108 of them with one. With H behind the real router ten of `web`'s tests
pass on linux-clang and linux-gcc: `web_test`, `web_bind_test`, `web_predicates_test`,
`web_coro_test`, `web_pull_test`, `web_match_fuzz_replay`, `web_arena_test`,
`web_serve_test`, `web_error_test` and `web_heads_test`. Image bytes: `footprint.py diff`
on kvm-x86_64 and qemu-aarch64.
