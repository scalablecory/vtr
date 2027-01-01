# Self-review: larger QUIC datagrams with a probe of the path

Phase 16, step 5 of `plan/adhoc/phase-16-quic-batches.md`; merged as d5d9573b7, no fixes.

**What the next worker should do differently**

1. A probe, or any send that may be refused, gets its table of who waits for it before the
   code. The reader found that a flush waited a round trip for a refused probe (F2); the
   row "refused, with a flush behind it" would have shown it.
2. A mark on a stream ("has a tail", "was promised") is tried against each later event on
   that stream: a cut write, a reset, a second flush. F3 and F4 were two cells of it.
3. Cut a comparison to what answers the question before its first run. Two runs over 1,000
   seeds, two rings, both sizes and three loss rates were stopped without a number; one
   rate, one ring and 200 seeds took 16 s a side and answered it.
4. Ask of a test fixture whether it lets the new thing happen at all: HTTP/3's client took
   only 1,200 bytes, so its first test of probes sent none and could not fail.
5. After a repair of who waits, run the component's whole set at once. F1 made clients
   finish sooner, and a case of `quic_shared_rings_test` lost the crowd that it needs.
6. Note a seed that fails with its test's name. Of "seed 140 of the lossy test" I first
   wrote the wrong test into the plan, and found the right one only by a search.
7. Write a sentence about a tool's result from its output: I wrote "no mutation entry
   without a pass" where the tool said that 502 had no run on record.

**What a tool should do**

1. `tools/probe.py` with two revisions of a library with sources, over the same seeds: times
   for each seed, and how many end sooner, later, alike. I wrote that by hand (a script of 40
   lines that takes the compile commands apart), and relative paths broke it.
2. `check.py done` names a test that is red on main too as main's, and does not end FAILED
   for it alone (`web_client_cost_runs`).
