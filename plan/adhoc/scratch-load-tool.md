# Scratch: batch 1 of phase 12r, the load tool

A design, not begun: nothing is built until the lead says so. Items and reasons are in
`plan/phase-12r-benchmark-suite.md` and decision 0285; this is how. Removed before the
batch's report. Paths here are of files that do not exist yet, so they are plain text.

## Two programs

- **suite** (Python, benchmarks/suite/suite.py): starts, places and ends everything; reads
  the servers' CPU time; finds the rate for a share; makes the page and the comparison. It
  does nothing while a run is measured but read the counters once a second.
- **load** (C++, benchmarks/suite/load/): makes requests and measures them. It takes a
  plan of one run on its command line, prints a table, and writes one JSON file. It can be
  used alone against any server.

Why two: what ends a program must outlive it, and `load` has to stay small enough to be
trusted. Alternative: one C++ program, with process control for two systems in it.

## load, from the inside out

| Unit | What it is | Its judge |
|---|---|---|
| histogram | counts in steps of under 1 %, from 1 us to 100 s; what is above is counted as above; two add up | a sorted list of the same random values, percentile by percentile |
| schedule | moments drawn from a seed before the start, for a rate; or none, for the closed loop | mean and spread over a long draw; the same seed gives the same moments |
| mix | which call, customer, product and session comes next, from a seed; a cold session once only | counts over a long draw; no cold session twice |
| places | connections times requests at once; which is free; the queue of what is due and has no place | a plain model: a list of moments, searched each time |
| speaker | one connection of HTTP/1.1, 2 or 3: send this request, tell when which answer is whole | `http`'s, `http2`'s and `http3`'s own servers on the simulated network; then the servers of batch 2 |
| checker | status and length of each answer, all of one in a hundred | a server that lies in one byte, one length, one status |
| worker | one thread: network, places, speakers, histogram | the simulated network with exact answers |

Time is a clock given from outside, so everything but the sockets runs on virtual time.
HTTP/1.1 first, plain and TLS, whole and judged; then HTTP/2, then HTTP/3.

What a request's latency is: from the moment that it was due (with a rate) or was sent (in
the closed loop) until the last byte of its answer. Beside it, apart: how late the tool
itself was, from "a place was free and it was due" to the send.

## suite, placement and the stop first

- It reads its own affinity, divides it (a quarter server, a quarter tool, half databases;
  at least 1 each, and with fewer than 3 threads it says who shares), prints the division,
  the memory and the time, and starts.
- WSL: the suite starts itself again as the main process of a `systemd-run --user` unit,
  with that affinity as the unit's. Only so does the unit end when the suite is killed.
  Ctrl+C ends the program that asked for the unit and perhaps not the unit, so the inner
  suite also ends when its input is closed: tried first.
- Without a user's systemd it starts no servers, and says why. `load` alone still works.
- Windows: a small holder in C++ makes the job object with as many threads as it is told,
  puts itself in, starts the program, and ends when its input is closed or no line has
  come for 5 seconds. Started from Windows, the suite takes the affinity it has there.
- `--memory` sets the unit's and the job's limit; without it there is none.
- No limit of its own on threads. On this PC an agent's shell is bound to 4, and that is
  all that the rule of the plan needs.

Every way to end, against everybody who is still there:

| | the server | the databases | the Windows side | the page |
|---|---|---|---|---|
| the end of the time | ended | ended | ended | written |
| Ctrl+C | ended | ended | input closed: ended | none, and it says so |
| `kill -9` of the suite | the unit goes with its main process | the same | no line for 5 s: ended | none |
| the terminal is closed | as Ctrl+C | the same | the same | none |
| the server crashes | gone | ended | ended | the row says "crashed" |
| `load` crashes | ended | ended | ended | the row says so |
| `--memory` is used up | the unit is ended | the same | the job is ended | the row says so |
| WSL is shut down | gone | gone | no line for 5 s: ended | none |

## A command typed wrongly

| Typed | Answer |
|---|---|
| no server at that address | says so at once, no table of zeros |
| `--rate` above what the server can do | "rate not held: 8,100 of 10,000 a second", no percentiles that look good |
| `--rate 50%` without a server whose CPU can be read | refused, with the reason |
| `--at-once 8` over HTTP/1.1 to a server that does not pipeline | runs; the page says what was in flight |
| `--connections 100000` | refused when the memory or the ports are not enough, with the number that is |
| `--seconds 0`, `--runs 0` | refused |
| an address that is not this computer | refused without `--elsewhere`: a load on a stranger's server is an attack |

The last is new, and small: the tool is a thing that can do harm by a mistake.

## Order

1. suite's placement and stop, with their tests, on 2 threads.
2. histogram, schedule, mix, places, each with its judge.
3. HTTP/1.1, plain, against the C server with a set delay and against `wrk`; then a
   reader.
4. TLS; the search for a share, with a stand-in whose cost for each request is set.
5. The result file, the comparison, the page.
6. HTTP/2; HTTP/3.

First thing to run for the owner: after 3, against hello-web.

## How long the baseline takes

A start is what counts (`compare.py`), and a row needs about ten of each server; so the
runs become short, and a start serves all rows. Ten starts of three servers are 30, as
A B C, C B A, ...: each two servers take turns, and a pair is judged from the same files.

| | Seconds | How often | Minutes |
|---|---|---|---|
| a row for itself: databases 5, server 1, warm-up 13, five runs of 7 | 54 | 30 x 5 protocols x 4 loads | 540 |
| one start for all rows: databases 5, server 1, warm-up 15 | 21 | 30 | 11 |
| its rows without a rate: warm for the next protocol 5, one run of 2 + 5 | 12 | 30 x 5 protocols | 30 |
| its rows with a rate: one run of 2 + 5 at each of three | 21 | 30 x 1 protocol | 11 |
| before them: `conformance.py`, and the rates for three shares | 150 | 3 | 8 |
| **together, without the first line** | | | **60** |

- The first line is the plan as it was: nine hours.
- The rates are found once for each server, before the starts. The rate at which all three
  are compared is the lowest one held. At their own rates for a share each has its own.
- Each start begins with another protocol, so that what the runs before left in the
  database falls on each row alike. The databases are fresh for each start, not for each
  protocol as the plan has it: that alone is 10 minutes more, and 42 with a server and a
  warm-up for each.
- Not measured yet: whether one run of 5 s is enough. It is when the noise lies between
  the starts. Twelve starts with five runs of 5 s, split afterwards, show it.

## Not known yet

- Whether closing the input of a Windows program started from WSL reaches it when the
  suite dies; so the 5 seconds.
- Whether `load` can fill a server with as many threads as its own over TLS, and how much
  the databases need for each of the server's: the default division follows from both.
- How far apart `wrk` and `load` may be on a shared computer: measured first, then bound.
