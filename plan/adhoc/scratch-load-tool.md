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

## The baseline in one command

    python3 benchmarks/suite/suite.py FOLDER

An hour on 8 cores: ten starts of each server, one result file for each start, and the
page (`FOLDER/page.txt`, also on the screen). The same command goes on in a folder that
was begun, and makes the page alone when all is there. `--starts 1` tries it in 13
minutes, without a verdict. `--servers`, `--division 2/2/4` for another choice.

**The first baseline** gives each server one processor (the PC lead, 2026-12-29): server
0, tool 2,4, databases 8,10,12,14, by HTTP/1.1 and HTTPS,
`--division 1/2/4 --protocols http1,https`. vtr's shop does not run on every core yet, so
the suite refuses it on more than one processor, with that reason, until it does.

**What it does,** with minutes as reckoned (to be measured in the first run):

| | What | Minutes |
|---|---|---|
| 1 | Looks, and starts nothing yet: each server is of the sources that are there (`built.py`), the tool is an optimized build, the processors that this shell may use, what else computes on the computer now, free disk and memory, the lock of measurements. Prints the division with its reason, and how long all takes. | 0 |
| 2 | `conformance.py` on each server. One that fails is not measured. | 3 |
| 3 | The rates at which each server uses 25, 50 and 75 % of its processors, once. | 5 |
| 4 | 30 starts, in turns A B C, C B A. Each: fresh databases and a server (6 s), warm-up (15 to 20 s), `browse` without a rate by five protocols (12 s each), `browse` by HTTPS at its three rates and at the common one (7 s each). | 55 |
| 5 | The page. | 0 |
| | **together** | **63** |

- The common rate is the lowest of the servers' rates at 75 %, so each can hold it.
- The protocols are HTTP/1.1, HTTPS, HTTP/2, h2c and HTTP/3. h2c has its row without a
  rate alone. Each start begins with another protocol, so that what earlier runs left in
  the database falls on each row alike.
- Other commands have the runs of 20 minutes, TechEmpower's tests and the other scenarios.
- One run of 5 s for each row is enough only when the noise lies between the starts. The
  twelve starts of the quiet window say it. Else each run becomes longer, and the whole is
  divided over two calls of the command. No row and no start is dropped for it.
- Three servers are three pairs. Each pair's page is judged at 1 in 300, so that the whole
  page names a wrong difference in 1 of 100.

**What the page shows first** is the answer, in words, then the main line, then the rest:

```text
(numbers invented)
Tokio answers 41 % more requests a second than vtr, and vtr 60 % more than ASP.NET Core.
browse, HTTP/1.1, 64 connections, 10 starts of each in turns, 2027-01-05

  requests a second        vtr      Tokio   ASP.NET Core   who was full
  HTTP/1.1              27,000     38,000        17,000    the server
  HTTPS                     ...

server on processors 0,2; tool on 4,6; databases on 8,10,12,14: the databases have spare
time (71 % busy at most), the servers have not. 2 processors say nothing of many.
```

Then P50, P90 and P99 at the common rate, those at 25, 50 and 75 %, memory, and the CPU
for a request. Last the three programs' versions and what was not alike. Where no
difference shows, the first line says that, with the difference that would have shown.

**A row that was not measured stays on the page** with its reason in place of the number,
never as a zero or a gap, and the first line names a server that is missing:

| Why | The row says |
|---|---|
| there is no such server or protocol yet (vtr's HTTP/3, Hyper-V) | not measured: vtr's shop does not speak HTTP/3 yet |
| the server fails `conformance.py` | not measured: it answers POST /orders wrongly (the first fault) |
| it is of other sources | not measured: built from other sources; `servers/build.py NAME` |
| the databases or the tool were full in most starts | the number, and "no verdict: the databases were full, the server 40 % idle" |
| the rate for a share was not found | not measured: with 75 % asked for it was full at 62 % |
| wrong answers, or a server that ended | not measured: in 3 of 10 starts it ended |
| it was stopped before | not measured: 4 of 10 starts; the same command goes on |
| `/fortunes` and `/cached-queries` on Tokio | not measured: they wait for two packages |

A start that failed is repeated once, at the end, together with the starts of the same
turn: else its partners were measured on another computer than it. A second failure is a
result about the server, and stands in the row.

**Careless use:** another program that computes on our processors is named before the
start, and again on the page when it came later. With fewer than 4 processors it refuses,
and names `--share` for a trial whose page has no verdict. A file of another commit or
another division in the folder ends it with the name of the file: a page never mixes two.

## Not known yet

- Whether closing the input of a Windows program started from WSL reaches it when the
  suite dies; so the 5 seconds.
- Whether `load` can fill a server with as many threads as its own over TLS, and how much
  the databases need for each of the server's: the default division follows from both.
- How far apart `wrk` and `load` may be on a shared computer: measured first, then bound.
