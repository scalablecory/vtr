# Self-review: phase 12m, decision 0261, a finished layer over the protocols

## 1. Header

2026-12-26. Phase 12m's shared item "a finished layer over the protocols"
(`plan/phase-12m-apis-from-examples.md`), branch `worktree-agent-a78506b995af01f17`,
reviewed at `e6b9cddef`, merged as `e1a960316`. Documents only. The lead's merge had no
conflict and no fix. Two decisions came with it: the client will be able to say which host
a request was at when a redirect failed, and the header limit stays at `http`'s 8,192
bytes unless told.

## 2. Process

- **The stop point worked, and I nearly wasted it.** I sent the first part (`81c7e4fba`)
  and went straight on to write D to K in one Edit of some 430 lines. The lead's points
  came while that call was waiting, so it did not run, and most of its text was cut or
  rewritten: G and K dropped, I and J reduced to a paragraph and an option, the grade
  section replaced. After a stop point the right work is what an answer cannot change (the
  table of the libraries, the outside APIs, the 12m items' file lists), not more of what
  is being judged.
- **I ordered by value and forgot to order by use.** The first part said "Building goes A,
  D, B, C" with A whole, which is four items before a visitor can run anything. The brief
  asked for value "to a person who tries vtr"; a thin slice through A, D and B follows
  from that, and the lead had to say it.
- **Reading first, all of it, was too much in one go.** Some 45 guides' openings and the
  examples went before one line was written, and the conversation was summarized before
  the first commit. The line counts, the 12m lists and `failure.hpp` were then read again.
  Writing the table of the libraries while reading would have kept that work.

## 3. Inefficiency

- The same example files were printed whole two or three times, among them
  `web_json_first.cpp`, `http_fetch.cpp` and the `virtio` demo, because their first
  reading was only in the summary as totals.
- One `grep` for DEPS in three storage CMake files gave about a hundred lines, of which I
  needed two.
- `WebFetch` answers about code are not evidence. The page for embassy-net's example came
  back as "27 code lines before `listen`"; `curl` and `awk` on the raw file gave 41. The
  27 stood in the record for some minutes.
- `rewrap.py --fix` over the record after each round of edits makes the next Edit's text
  stale. Three rounds, and each needed a look at the new line ends.

## 4. Rework

- **Rule 7 promised what the code cannot do.** I wrote that `what()` gives "a text that a
  person can act on" from the summary of decision 0096, without opening
  `libraries/core/core/include/vtr/core/failure.hpp`: the text is static and an exception
  has at most 24 bytes beside its base. The lead found it. A design that leans on an
  existing type has to read that type first.
- **"Only the status is a value"** forgot cancellation, which 0096 item 4.5 makes a value.
- **"The function is the same" on a board** was wrong for HTTPS: no authorities, no time.
  I had written the need for both a few lines above.
- **70,415 bytes for an idle connection** stood under my own rule that an idle object
  holds no buffer. Nobody but a reader compares a record's rules with its own designs; I
  should have gone through the eleven rules for A, B and C before the stop point. The
  points on `what()`, on the board and on these bytes would all have come out of that.
- **A web server's limits:** I wrote "a default for every pool, limit and counter" with
  `INTENT.md`'s "If nobody configures a limit, there is none" already read.
- **My report claimed too much in one place.** It called slice 1 new files only, with
  `uri`'s redirect rules in a bracket. The record's table still says "new only".

## 5. The work product

- The record is 720 lines. It is the proposal, the survey and the build plan in one. The
  table of the libraries (some 35 rows) ages with every guide; it would be better as a
  line "Its user" in each README, with the table generated. Worth doing with the open 12m
  item on the guides' first paragraphs, not now.
- The target programs were never compiled, not even against stubs. Things in them that
  only a compiler settles: `net::run` with a generic lambda, a `std::optional` of an
  answer that holds a connection, `text()` refused on a temporary, `co_await` in a
  `println` argument. Slice 1 should start with the two programs over a stub header.
- The redirect case is not in the record: which host failed after a redirect. The lead's
  decision for slice 1 closes it, and item 7 should then say so.
- "Lines before the first useful one" has a start and an end that I chose by hand for each
  file. The numbers are right for those lines; another person would get others.

## 6. Scripts and tools

- **Counting set-up lines** was written twice as inline Python (code lines without
  comments, includes and blanks, between two texts). A `tools/usage/usage.py setup NAME`,
  which prints for each example the lines of `main` before the call that runs the program,
  would give 12l's first point a number, and show whether slice 1 took them away.
- **The guides' openings** were pulled with an `awk` loop three times, each cut
  differently. `tools/usage/usage.py openings [AREA]`, one paragraph and the grade for
  each guide, would have been one call.
- `tools/decisions.py items NNNN` cuts each item to its first line. For a cited item I
  went back to `awk` between two markers; `items NNNN 12` should print the whole of
  item 12.

## 7. Instructions

- `vtr-worker.md` says "A file that does not exist yet (a proposal) is written as plain
  text, not in backticks". That was enough, and the checks agreed with it.
- The brief asked for programs of "10 to 25 lines" with seven facts for each opportunity
  and a record "short enough to be read". With eleven opportunities both cannot hold. The
  later line, "what is detail for one opportunity belongs in its 12m item", solved it and
  belongs in such a brief from the start.
- The brief's list of candidates had a card and USB on it, and I kept both at first though
  they are not protocol work, because they were on the list. It said "to check and not to
  accept" of the pattern only.

## 8. Recommendations

- **Agent file:** after a stop point, go on with what the answer cannot change, and say in
  the message what that is.
- **Agent file:** before a design goes out, hold each of its programs against each of its
  own rules, and open the header of every existing type that a rule relies on.
- **Prompt:** a brief for a proposal asks for the first slice that a person can run, with
  its files, in the first part.
- **Script:** `usage.py setup` and `usage.py openings`; `decisions.py items NNNN ITEM`
  with the item's whole text.
- **Rule:** a number about somebody else's code comes from their file, counted here, never
  from a fetched page's summary.
- **Code:** slice 1 begins with `trains` and `fetch` compiled against a stub.
