# Self-review: who is in the network, by one object (`net::service_browser`)

- **Date:** 2026-12-27. **Plan item:** 12m, section G of decision 0261, second half.
- **Branch:** `worktree-agent-a2f650b62030b4aca`, 5a61e980b, merged as a7f8c1daa.
- **The lead's notes:** no conflicts. The two places in the model where it forgives were
  read and are bounded. My A-new is A76. The checks after the merge had not ended when
  this was written.

## Process

The first commit is of 01:55 and the last of 07:19. The first version was there at 02:42
(4874a69e5). What followed was repair: a new shape at 03:28 (e43a056c2) and another at
04:29 (528258d9a).

**The model came last and belonged first.** The first version had cases by hand and a fuzz
target, all green, and a reader found 18 faults in it. After the second shape, the same
reader found 8 more with a model of random networks that they had written. Only then did I
make one of my own. Which faults it could have found, had it been the first file:

| | it would have | with a rule that I did not know | it cannot |
|---|---|---|---|
| first look, 18 | F4, F5, F10, F14, F15 | F3, F16 | the other 11 |
| second look, 8 | 1, 2, 3, 4, 5 | | 6, 7, 8 |

This is my judgement from reading the model, not a run on 4874a69e5, whose book has
another interface. Measured are two things: on 508864475 the model fails in two of its
four cases, and the reader's own model showed number 4 in 263 of 3,000 seeds.

- **What it would have found** is nearly all about who has a place, which services are
  one, and what happens after refused memory: 10 of 26, and the ones that cost two shapes.
- **What it cannot find** is of four kinds. A waiter that nobody wakes and a send that
  fails lie above the book (F1, F2, 6). Too many questions, or too late ones, are not in
  its answer (F6, F8). Work that grows with the square is only slow (F7, 7). Texts,
  sizes and odd characters are not modeled (F11 to F13, F17, F18), nor are port 0 (F9)
  and senders chosen to collide (8).
- **It also found what no reader did:** a rename within a second told as gone for 100 ms,
  a sender that lost a place to names taken over from a silent device (seed 8423), and a
  known name pushed out when memory was refused. The last needed 15,000 more seeds after
  15,000 clean ones.
- **It was wrong itself** in seeds 3375, 1318, 553 and 122462. Each time the RFC decided,
  and each was traced before anything changed. That is the price: about as many faults of
  the model as of the code, late in its life.

So a state that answers "what should the program see now" gets its model before its second
case by hand, and the reader gets the model with the code.

## The 38 KB

**The number was wrong, and I had reported it.** It is the growth of
`freestanding_link_probe`. That program has a second table over an allocator of its own
(19,426 bytes in one function, where the old form took some 10,000 of `app_main`), and it
never calls `next()`, so the linker drops most of the book's work.

`fridge_uefi` has no browser, and its diff is 0. So I put a followed one into it for a
trial and took it out again. On `kvm-x86_64` it costs **75,168 bytes of `.text` and 10,000
of `.rodata`**, on an image of 462,187. In symbols, 74,419 bytes:

| part | bytes | functions |
|---|---|---|
| `mdns::browse_table`: who said what on a link, and what to ask | 31,254 | 39 |
| `service_book`: one list over all links | 15,514 | 27 |
| other parts that it brings in: IGMP, `when_all`, `shown_text`, SipHash | 13,055 | 42 |
| `service_browser`: `run`, `next` | 6,733 | 8 |
| the ears: sockets, sending, waiting | 5,538 | 8 |
| the trial's own coroutines | 2,325 | 6 |

The functions are many and none is large: the greatest is `on_pointer` with 2,521 bytes.
The old browser was not measured in the same way, since it needed a name. For a size step
I would look, in this order, at:

1. **The table and the book do one job twice.** Both keep records by hash, take blocks,
   wait after refused memory and make room. `most` has moved into the book, so
   `make_room` and `offered_by` in the table may shrink. I have not tried it.
2. **What is a template over the allocator and the note.** `heard_query`, `on_pointer`
   and `write_question` name both types and use little of either. An image has one
   instance, so this helps only a program that has two, such as the link probe.
3. **`net::machine` asks over IPv4 alone,** and the code for two families, zones and
   several links is there all the same. A book for one link and one family would be the
   largest cut, and a second shape to test.

## A newcomer's trial: the text, or the API?

Two newcomers wrote a program from the guide alone.

- **The first changed the text only.** They had guessed three names: how to wait, how to
  pull a neighbor's plug, how a token is asked. All three existed and the guide did not
  say so.
- **The second changed the API once,** and in the test library only: a made-up neighbor
  got `describe_as` and `switch_off`, since nothing could say another text or goodbye
  while a program ran. One more guessed name (`stop.cancelled()`) went into the text.

So one trial of two, two functions, and none in `neighbors` itself. The reader who held
the guide against the code changed more of it: `wait_for_name` gives a copy where it gave
a pointer into a frame, and a lack of descriptors is no longer told as a missing cable.
A newcomer shows what cannot be found. Someone who tries to break what the guide says
shows what is wrong. The order newcomer, then reader was right, and a third newcomer would
be needed to say that nobody guesses wrong any more: the plan says that none has been
through without a wrong guess.

## Inefficiency

- **`mutate.py`'s pass that compiles each mutant** took over 12 minutes for 58 entries on
  a test of many files, before the run compiled them again. `--no-compile` is A76's story.
- **Two rounds of mutants where one was enough.** Of 58 on the book 16 lived. Two were
  lines that nothing needed. The others had cases that another path answered at the same
  moment: a new question and an old one both due, for example. Two of the new cases had
  the same fault once more. Writing down beside each case what else could make it pass
  would have shown it.
- **An `--append-to` spec went stale by the next repair** (`keep_known` got an argument).
  `--check-spec` found it in seconds, but only when I committed.
- **I waited with `sleep` in the foreground** for most of the closing hour, since a turn
  that ends asks for the report.

## Rework

- **`most` was decided in two places,** in the table for a link and in the book for all.
  Three of the eight late findings (1, 2, 4) came from that. The question "who else counts
  this?" was on no list of mine before the code.
- **`hyperv-board` came to main while `find` changed its answer.** Its example no longer
  compiled after the merge, git saw no conflict, and tidy in the second gate found it. I
  had looked for callers before the change, and after the merge only in names of
  browsers. The rule says to grep again after each merge; I grepped for the wrong name.
- **The size in the plan** (above) stood there for four hours, since I took the probe that
  was there for a program that uses the feature.
- **The changelog** kept the old title of a hazard that the lead's line had renamed in the
  README. I saw it by chance: the release step compares the two from version 0.4.0 on.

## The work product

- `service_book` in two `detail/` headers with 27 functions is much for "a list of
  printers". Its parts (groups by name, divide, settle, places) are each tested, but
  somebody new needs the model's header comment to see what it is to do. That comment
  should open the book too.
- `find_services` with `most` still says nothing of who was left out. `service_browser`
  has `left_out()`. One struct as the answer of both would have been the better shape.
- No real printer has answered it. Everything above is right against avahi, Windows'
  loopback and devices that I made up.

## Instructions

- "Measure an image that links the changed code (`nm` it first)" is the rule that I
  broke: I looked for the names of the browser in the probe and found them. It should say
  to look for the function that does the work, and to call every public function.
- The order "reader before mutants" was worth its time: both shapes would have thrown the
  mutants away.
- `careless.py` was refused to me by the permission check, and I left it. The gate has got
  it as a step since, so it ran there in both gates without my asking for it. Whether that
  is wanted is for the lead to settle, with the owner if need be.

## Recommendations

- **agent, rule (tests):** a component that keeps what others say and tells a program its
  sum gets a random model before its first review. The reader is given it, with the places
  where it forgives.
- **code:** `freestanding_link_probe` calls `next()` or loses its second table, and a
  fridge with a browser becomes an image with a footprint, so that a size step has a
  number that a test keeps.
- **code:** the size step above, starting with what table and book both do.
- **script:** `check_release.py` compares the titles of the hazards in README and
  CHANGELOG below 0.4.0 too, at least where the CHANGELOG lists them.
- **agent:** after a merge, build the users of each interface that the branch changed
  (`check.py list --users`), not only grep.
- **prompt:** a guide gets a newcomer for its words, and then a reader who tries to break
  its sentences, in this order.
