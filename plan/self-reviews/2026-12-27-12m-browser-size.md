# Self-review: what a search of the network costs an image

- **Date:** 2026-12-27. **Plan item:** 12m section G, "What a search costs an image".
- **Branch:** `worktree-agent-a6404b8253b2f58fa`, reported at fc190a15c, merged as
  d11d768f6.
- **The lead's notes:** no conflict; the library part of the diff read line by line and
  found equal in what it does. The round over all platforms was running when this was
  written.

## Process

The image, its test and its gate took from 07:33 to 07:56, the benchmarks until 08:02, the
three reductions until 08:38 (times of the commits). The rest, until 09:22, was merges,
documents, proof and an old bug. Benchmarks and the saved old binaries before the first
reduction were the right order: each step was judged for bytes and instructions at once.

What I would do otherwise:

- **Fuzz before the first change, not at the end.** The first 60 s of `mdns_browse_fuzz`
  after the reductions failed, twice, in code or a check that this branch had not made. I
  had to show that with the old headers. A minute on the old code at 07:33 would have
  found the known answer with a TTL of 0 as main's.
- **One program for each public call first** (`tools/footprint/size_table.py`). I began
  with a list of the largest symbols, as the worker of the smaller erase did, and it cost
  him his best find. Here one image with one call was measured. Whether a program that
  only calls `next()` links steps that it never takes was not asked.
- **A fresh reader.** There was none, though this code reads what strangers send. The
  random model's equal hashes stood in for one, and the lead read the diff afterwards. The
  report said so; asking at 08:38 would have been better.

## The three steps, in other libraries

What each brought on kvm-x86_64, in the order done: the look-up by a key 6,624 bytes of
`.text`, `gnu::cold` 5,184, shared functions 3,712.

**1. A look-up by a key without building it** brought most, and is the only one that also
made the code faster. It needs a place where a large value (a `dns::name` of 264 bytes) is
made only to be compared, and inlined several times. No tool shows such places: I found
this one by reading. I looked for none in hello_web and can name none there.

**2. `gnu::cold` for what is rare** is the cheapest to try: a word at a declaration, no
change of behaviour, and `insn.py` says at once whether the choice was wrong. It pays
where a large function runs once for a connection, a start or a person's look.

**3. Shared functions for what templates repeat** pays by the number of copies. The
browser had few types, hello_web has many. It costs unwind tables (+2,192 bytes here), and
a call.

The candidates below are from the symbols of `hello_web` on kvm-x86_64. **Nothing of it
was tried**: the bytes are what is there, not what would be saved. "Repeated" is the sum
of all copies less the largest one, an upper bound that no change reaches, since copies
for different types differ.

| Where | Copies | Bytes | Repeated | Which step |
|---|---|---|---|---|
| `log::logger::push` | 43 | 30,313 | 28,738 | 3: one copy for each list of argument types. What does not depend on them (the slot, the stamp, the count of dropped ones) could be one function. It is hot: count it. |
| `tls::server`: `answer` and the lambdas in it | 46 symbols | 43,617 | not summed | 3: a copy for each provider and each hash. A handshake is rare beside its records, so 2 fits too. |
| `x509`, by namespace | 11 | 11,875 | 8,455 | not told: these are several functions, not copies of one |
| `log::site_of` | 91 | 5,824 | 5,760 | 3: 64 bytes each |
| `http::connection`, over TCP and over TLS | pairs | 4,299 and 4,306, 4,208 and 4,047, 3,131 twice, 3,111 twice | about half | 3, through a stream that hides its type: a virtual call for each read, and frames that move. A design, not a clean-up. |
| `web::format_status` | 1 | 15,416 | - | 2: runs when a person looks |
| `quic::encode_transport_parameters` | 1 | 9,698 | - | 2: once for a connection |
| `net::stack`'s and `quic::connection`'s constructors | 2 | 3,794 and 3,271 | - | 2 |

The 59 bodies of coroutines (`.resume`, 102,164 bytes) are the largest group of all, and
my steps say nothing about them; the smaller erase's review does. I would start with
`gnu::cold` at `format_status` and `encode_transport_parameters` (two words, an hour with
its proof), then `logger::push`.

## How the speed was kept, as a recipe

1. **Name the hot paths by what happens on a network,** not by function: a printer says
   again what it is (most messages), one comes and goes, a stranger invents one. Each gets
   a benchmark before the first change.
2. **Keep the old binaries** (a copy of each `*_bench`), and compare with
   `tools/perf/insn.py BENCH --base OLD`. It counts instructions, so load does not matter,
   and it takes seconds. Run it after each step, beside the size.
3. **Say what is rare by its caller:** what no message of the hot paths reaches gets
   `[[gnu::cold]]`. Clang also takes a branch to a cold call as the unlikely one.
4. **A step that adds instructions is weighed against the start, and told.** After step 1
   the three counts were 10,488, 28,425 and 5,168. At the end they were 10,693, 30,093 and
   5,275: steps 2 and 3 gave back a part of what step 1 had won (the merge with async
   frames lies between, so the shares are not separate). Against the old code all three
   are still lower: 12,823, 33,432 and 5,450. My report gave only first and last; this
   belonged in it.
5. **Hold behaviour by a hash.** The random model prints a hash of all that a program is
   told; old and new code ran over the same 30,000 networks for each of 9 settings.
6. **Know the floor.** The file at `-Os` and at `-Oz` says what the compiler alone would
   give (41,958 and 36,357 bytes), and so when to stop.

What the recipe lacks: instructions are not time, and no time was measured. A shared
function can cost more in misses than it shows here.

## What the "other" 3.5 KB are

Mostly the browser's own code under other names, not growth elsewhere. On kvm-x86_64 the
sum is 3,489 bytes:

- 1,034 are `give_block` and `take_block`, new shared functions that my script did not
  count to the table;
- 1,154 more are helpers of `mdns` that are functions of their own now: `name_in_data`
  199, `name_hash` 192, `hash_links::take` 175, `browse_config::valid` 156, `next_record`
  149, `service_types::valid` 146, `shown_name` 137;
- 771 write an endpoint as text (`io::text` for IPv4 and IPv6), and 725 are
  `dns::writer`'s header and question and `dns::name::assign`. They were inlined into the
  browser, and the image without one has no function for them;
- `service::url` went down by 846;
- the rest are functions of 114 bytes or less.

So the parts in my report move bytes from "table" to "other": the table's 17,755 and the
CHANGELOG's sentence about it count its member functions alone, and with `give_block` and
`take_block` it is 18,789. The totals are not touched. `footprint.py diff --symbols`
cannot answer this: the merge base has no `fridge_home_uefi`. The answer is from saved
images.

## Inefficiency and rework

- **All was measured twice,** as async frames came to main between the steps and the end.
  Merging main before the first measurement would not have helped, but asking the lead
  what was about to land would have.
- **The first gate was lost to `test_look`,** which failed once at load (5 min 29 s). I
  inferred a lost POST from the log and did not reproduce it.
- **An invented number** (13,113) stood in the CHANGELOG for some minutes: written from
  memory. The rule against it is right.
- **"Usage guide unchanged:"** was wrapped into the middle of a line by `rewrap.py`, and
  the release step reads it only at a line's start: one more commit.
- **Three of my new mutants survived at first.** Each was a missing case. One of the
  fridge's survived because the test's made-up hub takes any path; its oracle is an image
  now.
- The commit message of 8edfbdcc2 is garbled, and cannot be repaired.

## The work product

- The gate's limits leave 172 and 216 bytes (49,328 of 49,500; 46,984 of 47,200). That is
  tight: the next honest repair in `mdns` may stop there. The TTL fix alone took 48.
- `take_block` and `give_block` are free functions in `browse.hpp`, public and in the
  CHANGELOG as an addition. They are for the browser alone and would sit better in
  `detail/`. Small, worth doing when the file is next opened.

## Scripts and tools

- **`footprint.py diff` between two targets or two saved images** (`--elf OLD NEW`), with
  parts named by regular expressions: I wrote `parts.py`, `list.py`, `op.py` and
  `other.py` for it. Each of my numbers "home minus plain" came from them, and one mistook
  new helpers for growth elsewhere.
- **`footprint.py repeats IMAGE`:** symbols grouped by their name without template
  arguments, with count, sum and largest. It gave the table above in 40 lines of Python.
- **`mutate.py --since` in a batch that changes a common test file** selected 322 entries,
  27 to 104 minutes; `--reason entry,function` left 51. The second is what an agent needs
  at the end (`plan/tools.md` A51).
- **`rewrap.py`** could leave a line alone that begins with "Usage guide unchanged:".

## Instructions

- "then fuzzing, in a job of its own" stands in the order at the end. For work on a parser
  that exists, a minute of its target on the old code belongs before the first edit too.
- "Keep the documents for the waits" and "Copy every number ... from the file that records
  it" pull apart when the numbers move after the documents: the TTL fix came later, and
  the plan and the CHANGELOG say what was so 48 bytes before it.

## Recommendations

1. agent: a minute of the component's fuzz targets on the unchanged code, before the first
   edit.
2. script: `footprint.py` compares two saved images or two targets, with parts by name.
3. script: `footprint.py repeats`.
4. script: `rewrap.py` keeps "Usage guide unchanged:" at a line's start.
5. code: try `gnu::cold` at `web::format_status` and `quic::encode_transport_parameters`,
   then look at `log::logger::push`.
6. skill (`measure`): the recipe above, for work that makes code smaller.
7. code: `take_block` and `give_block` to `mdns`' `detail/`.
8. tool: `tools/browser/page.js` sends its report once; try again when the connection is
   lost, with a test that loses the first one.
