# load: how many requests a second a web server answers, and how long they take

One program that puts a load on any HTTP/1.1 server and measures it (phase 12r, decision
0285). It is a part of the benchmark suite and works without the rest of it.

```sh
tools/check.py build -p linux-clang load
build/linux-clang/vtr/load/load http://localhost:8080/
build/linux-clang/vtr/load/load http://localhost:8080/ --rate 10000
build/linux-clang/vtr/load/load --help
```

The first command gives the server its next request as soon as it has answered one, so it
shows how much the server can do. The second asks for 10,000 requests a second, whatever
the server does, and shows how long people wait at that load. The program runs on Linux
and speaks plain HTTP/1.1.

| Option | Meaning | Without it |
|---|---|---|
| `--connections N` | connections to the server | 64 |
| `--at-once N` | requests under way on each connection, as a pipeline | 1 |
| `--rate N` | requests a second | as many as are answered |
| `--seconds N`, `--warm-up N` | the measured time of a run, and what is before it | 10 and 2 |
| `--runs N` | runs; the table has their median, the lowest and the highest | 3 |
| `--threads N` | threads that make the load | a quarter of the processors that it may use |
| `--elsewhere` | the server is on another computer, and you may load it | refused |

To keep it, or the server, on some processors, start it with `taskset -c 0-3`.

## What the numbers mean

- **Requests a second** are right answers. An answer is right when it has the status and
  the content of the first one, which the program asks for before the load. Wrong
  answers and lost requests are told apart, under the table. When the first two answers
  differ, the page changes by itself, and only the status of the others is checked.
- **P50, P90 and P99** are the times within which 50, 90 and 99 of 100 requests had their
  whole answer. They are read off a histogram whose error is under 1 %.
- **With `--rate` a time counts from the moment that the request was due**, not from when
  it was sent. A server that stands still for a second lets everybody wait who comes in
  that second; a tool that sends nothing meanwhile would see one slow request on each
  connection. The moments are drawn at random, as people come.
- **Without `--rate` the times are those of a full server.** They grow with the number of
  connections, and say little about how long people wait.
- **`>` before a time:** some requests had no answer 2 seconds after the end, so the true
  time is longer.
- The program says when it was itself too slow, and when a rate was not held.

The server and the program share one computer, so they take processors from each other. A
result says nothing about a server that has a computer of its own.

Untrusted input: the answers of the server, fuzzed by `load_answers_fuzz`.

## Files

- `main.cpp`: the threads of a run, and their common start.
- `options.hpp`, `options.cpp`: the command line.
- `probe.hpp`: the first look at a server, and the right answer.
- `worker.hpp`: one thread's connections and requests, over any `net::network`.
- `answers.hpp`: reads and judges the answers of a connection.
- `schedule.hpp`: the moments of a set rate.
- `histogram.hpp`: the times, and the percentiles.
- `report.hpp`, `report.cpp`: the table and the lines under it.
- `system.hpp`, `system_linux.cpp`: processors, open files, ports, a thread's time.
- `tests/`: `stub_server.hpp` is a server on a made-up network and `plain_server.cpp` one
  on the system's sockets, both with a set delay.
- `fuzz/answers_fuzz.cpp`: the reader of answers says the same in one piece and in three.

## Verification

- `load_histogram_test` (7 cases): the percentiles against a sorted list of the same
  times; the schedule's rate and spread; the reader of answers at every cut.
- `load_worker_test` (14 cases): whole runs on virtual time with exact answers: the server
  that stands still with a rate and without, a rate that is not held, pipelines, wrong and
  broken answers, connections that end, nobody there, a server that never answers.
- `load_words_test` (13 cases): what is typed, the first look, and every line of the
  report.
- `load_program_test`: the program against `plain_server.cpp`, on Linux.
- Mutations: `tests/mutations.json`.

Beside `wrk` 4.1.0 (2026-12-28, linux-clang, 32 connections, one thread each,
`plain_server.cpp` with a delay of 2 ms, three runs of 3 s in turn, all on 4 threads of a
Ryzen 9 5950X in WSL2 with a load average of 5, builds among it): `wrk` had 13,194 to
13,337 requests a second and a P50 of 2.31 to 2.32 ms; `load` 13,432 to 13,599 and 2.38
to 2.39 ms. A comparison on a quiet computer is to come.
