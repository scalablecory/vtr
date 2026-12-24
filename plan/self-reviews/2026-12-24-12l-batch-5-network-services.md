# Self-review: dhcp, dhcp6, mdns and linklocal, their guides and defects

## 1. Header

- 2026-12-24. Phase 12l, batch 5 after `dns` (which has its own review), with the library
  batches `dhcp-defects` and `mdns-defects`. Items in phases 12l, 12m and 12h.
- `dhcp-defects`: accepted at 28556dd52 without changes. `usage-net-services`: the guides
  of `dhcp` and `dhcp6`, merged at b3f5a171a. `mdns-defects`: e6ce59339, with the guides of
  `mdns` and `linklocal`, merged as 085425f48.
- Conflicts at the last merge were in `PLAN.md` and `libraries/USAGE.md` only, both
  generated. No fixes by the lead. Afterwards the lead ran deps, the tests of both
  components and the twins on three presets, `hello_web_qemu` (all but HTTP/3), `m1_uefi`
  on two architectures and `mdns_test` on windows-clang. The outer tier was to follow.
- `dhcp-frames`, another worker's batch, fixed what the reader found in the two clients.

## 2. Process

- Writing the examples of a bad peer found the first defects before any reader did: a DHCP
  server that refuses every request was asked 12,500 times a second. I drafted `dhcp`'s
  examples before its library was right, so the drafts were corrected twice. Next time the
  bad peers come first, as tests, and the guide after them.
- I swept the stops of a program late, for `linklocal`'s guide, and found two more: a
  second `run` of `dhcp` got no address, and one of `mdns` was silent. The same sweep on
  `dhcp` alone, two guides earlier, would have found the first.
- The sceptical reader then found eight defects of behaviour in four libraries whose gates
  had passed. Section 9 says what would have found them.

## 3. Inefficiency

- Both fuzz campaigns rewrote the tracked corpora: 1163 files to restore.
- A `cat > /dev/null` without input hung a command until I stopped it.
- The first `usage.py` texts carried frame sizes that `dhcp-frames` was about to change.
  The lead's advice, to mark a number as today's, came after `mdns_cost` was written.

## 4. Rework

- **The 417 stops.** My report on `dhcp` said that 417 stops left no address behind. They
  looked at the machine's stack and not at the server: a client that was stopped while it
  checked its address kept the lease there. The number is in no document. The sweep was
  right and watched one party of two.
- **A sweep that was itself wrong.** After the merge of `dhcp-frames` my 122 stops showed 7
  failures. The sweep began the second run 300 ms after the stop, but a stopped client may
  now take 7 s to end, and two runs overlapped. It waits for the first run now, and all 122
  are right. I had been about to report a defect; a trace of one stop settled it.
- **Workarounds in code to copy.** `name_tag` called `link_changed(true)` and `any_address`
  called `set_mac` before each run. Both hid a library defect in an example. Both went.
- `any_address` did not tell its watcher when `run` ended, so that a display kept a dead
  address. A newcomer found it. My own `report` ended with the same token and hid it.
- The guide said that titles of 20 letters or fewer fit. Measured, it is 28.
- Of 18 new mutations of `mdns`, 3 survived and 1 was invalid. One survivor was a line of
  mine that did nothing; it is gone.
- The lead's proposed form for `mdns`'s two remaining `goodbye` frames changed nothing
  when measured, and was reverted.

## 5. The work product

- `mdns`'s frames cost 2.8 to 3.2 KB of code in two images for 1.3 to 1.9 KB less of
  frames at once under Clang. The limit was a quarter of the peak, and it was met. The
  code was not part of the limit, and I would have asked for that number first.
- `mdns` compares a set of services with the pool's buffer and not with the MTU. That
  should have been part of `message_size`. It is open in 12h.
- `mdns` and the two DHCP clients are still coroutines without a core of plain functions.
  Each defect of a second run was state left by the first one. A `run` that builds its
  state anew cannot have it: worth doing when one of them is next opened, not now.
- `any_address.hpp` is a composition with its own races, and lives as an example. The 12m
  item holds the wishes that would make it small.

## 6. Scripts and tools

- The sweep of stops was written three times as a scratch program (`dhcp`, `linklocal`,
  and after the merge). Proposal: `vtr/net/testing/stop_sweep.hpp`, a function that takes
  a scenario, a length and a step. For each moment it runs the scenario in a new simulated
  network, stops it there, waits until it has ended or its bound is over, calls the
  scenario's check, and prints the first moment that failed.
- I built a scratch program with the commands of an example, taken out of
  `compile_commands.json` and `ninja -t commands`. `tools/probe.py` has `--link` and
  `--flags`, which I did not look for. Whether they are enough for a program that includes
  an example's headers I have not tried.
- `tools/fuzz/campaign.py` has `--no-merge`, which I did not use. It would have saved the
  1163 files.

## 7. Instructions

- `.claude/rules/tests.md`: "For every exchange with a peer, a case for each thing the
  peer may do: accept, refuse, answer late, answer twice, never answer." Each is a single
  event. A peer that refuses for ever, and a stranger who is no peer, are not in it.
- The same file: "with the operation failing every time; the test bounds the steps taken".
  Right, but it is said of resources. The refusing server is the same fault in a peer.
- `.claude/rules/protocols.md` says nothing about what a protocol's tests must hold.
- The compliance matrices cite a test for a section, not for each way into it. RFC 6762
  11 had a case for a query sent to our own address. The query to the group from the same
  asker went another way through the code and was answered.

## 8. Recommendations

- rule (`protocols.md`): the list in section 9.
- code: `stop_sweep.hpp`, as above, before the list is applied to other libraries.
- rule (guides): an example that calls something "so that it works" before each run names
  a defect; it is filed before the guide goes to a reader.
- rule (guides): a claim from a sweep says which party was watched.
- agent: a 60 s fuzz run that checks a change uses `campaign.py --no-merge`.
- skill (`adversarial-review`): the reader who only reads found what the gates did not.
  Give a protocol library such a reader before its gate, with the list in hand.

## 9. What would have found the readers' defects

### Who found what

| Defect | Found by | What would have found it before |
|---|---|---|
| `dhcp`: a server that always refuses is asked without a pause | me, an example | a peer that gives one bad answer for ever, messages counted |
| `dhcp6`: a Renew answered without our IA, asked once a second | me, after the lead's question | the same |
| `dhcp`, `dhcp6`: an address that no host may have is configured | me, an example | each forbidden value, in each message that can carry it |
| `dhcp`: a second `run` gets no address; `mdns`: it is silent | me, a sweep | a second run after a stop at each wait |
| `mdns`: a host name with a space or a dot goes out | me | each forbidden value, from the configuration |
| `dhcp`: a stop during the checks leaves the lease at the server | the sceptical reader | a stop at each wait, with the peer's state watched |
| `dhcp`: a power cut that restarts the router too erases the stored address | the reader | a peer that is away longer than every attempt, then back |
| `dhcp6`: a second address, after NoBinding, is used unchecked | the reader | each rule on each path that leads to the action |
| `dhcp6`: a full address table is told to the server as a conflict | the README named it; the reader insisted | a resource exhausted at each step, the message sent watched |
| `mdns`: an asker who is not on the link is answered, 746 bytes for 34 | the reader | a stranger's packet by each way in |
| `mdns`: a goodbye from 0.0.0.0 | the reader | the address goes in each state, every packet's source watched |
| `mdns`: too long a set of titles is called a text that is not allowed | the reader | the largest legal configuration, each refusal told apart |
| `linklocal`: ten conflicts in years slow each later one | the reader | a simulated year, with rare events |
| the example `finder`: 32 invented names hide the real one | the reader | a stranger who fills each table with valid entries |

The parts existed: `tests.md` asks for exhausted resources and for a peer that refuses. They
were applied to one step, one event and one party. Most of the defects were in the product
of two things that were each tested alone: a stop and the peer's state, an off-link asker
and the other destination, an ending address and a goodbye.

No test would have found these: that a machine tells its name and services to everybody in
a café, that a claim about phones was not shown, that one counter has two readings. They
need a reader, and the list does not replace one.

### Proposed text for `.claude/rules/protocols.md`

It would stand after "Requirements, deviations and evidence".

```markdown
## What a protocol library's tests hold

Beside `tests.md`. Advice; not checked. The README's Verification names the case for each
line, or says why the line does not apply. Each line is a loop over all the places it
names, not one example of them.

In every case watch four things: the packets (source, destination, size, number), the host
(what is configured), the peer (what it still holds for us) and the counters.

1. **A stop at each wait.** Stop the scenario at every moment of a sweep whose step is
   shorter than its shortest wait, with a good peer, a bad one and none. `run` ends within
   the time that its header states; the host keeps nothing; the peer keeps nothing that a
   message could have given back.
2. **A second run.** After each of those stops, once `run` has ended, run the same object
   again. It does what a new one would, with the same address and with another. The same
   after an exception has ended `run`.
3. **What the library stands on goes.** The address, the link, the lease or the server goes
   in each state, the stop included, and comes back the same, another, or not at all; one
   case is longer than all attempts together. No packet leaves from an address that the
   host no longer has.
4. **A stranger's packet.** For each rule about who may ask or answer: a sender who is not
   on the link, one with another port, one with a false identifier, by each way in (to our
   address, to the group, to broadcast). Nobody makes us send more to a third party than
   the RFC demands; the case states the bytes in and out.
5. **A stranger's many packets.** Valid messages that fill each table and queue. The real
   peer still gets through, or the README says that it does not.
6. **The same bad answer for ever.** Each refusal and each useless answer, repeated without
   end: the messages sent in a simulated minute are counted and follow the backoff. The
   first refusal, the second, and the one after a success are cases of their own.
7. **Values nobody may use.** Each value that the RFC, or the host that takes it, forbids,
   in each message that can carry it (an offer and an acknowledgement) and from the
   configuration. With a good value beside it, the good one is used.
8. **Each path to an action.** For a rule "X before Y" (a check before the address is
   used), list the paths that lead to Y; each has a case.
9. **Each resource at each step.** Every step that takes a buffer, frame, socket or table
   entry is refused in turn. The peer is not told another reason than the true one, and
   one case gives the least that is enough.
10. **The largest that is allowed.** Every size at its limit together: it is sent, within
    the packet size that the RFC allows, or refused with a cause of its own.
11. **A long life.** A simulated year with rare events: no counter, backoff or table is
    worse at the end than after a day.
```

Claude's reading of its cost: lines 1, 2 and 6 are one sweep and a counter, and cheap in
the simulator. Line 4 needs a look at each rule of the RFC, and is where the compliance
matrix can help: a row would name the ways in.

I did not hold the four libraries, `dns` or `ntp` to this list. By the names of its cases
alone, `ntp` has none for a second run. That check is a task of its own.
