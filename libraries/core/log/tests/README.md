# Tests of log

- `log_test.cpp`: records, field types, truncation, filtering by level, category and sink,
  ring bounds and drop reports, drops at the end of a burst, a group refused whole, a
  reused slot's text, wraps, fan-out, a sink that logs.
- `log_text_test.cpp`: reals against `std::to_chars` and over every exponent, durations,
  escaping of controls and of a backslash (reversible), a cut sequence, malformed UTF-8, C1
  and bidi controls, the grammar, console lines, a marked console's approximate UTC, a
  record logged before a change of the wall clock printed as logged, a pre-1970 instant,
  colours, chunks, a `text_target` and its copy.
- `log_drain_test.cpp`: wake on a record without a timer, the waker guard, the batch yield,
  stop, sending sinks awaited, failure pause, drops while a send waits.
- `log_paced_test.cpp` (14 cases), over a UART model: a FIFO's worth per drain time with
  the core free, CR LF, a long line in windows, a slow UART not cut, a line a synchronous
  write ended sent again whole (a long one from its first window; not when only its end was
  left), a line cut by a stuck FIFO, by more than `line_restarts` synchronous writes or by
  stop, the notice and its count, a moved sink (over its window and over a `text_target`),
  lines printed as logged though the wall clock was set during their send.
- `log_cores_test.cpp`: the merge and its ties, per-core drop reports, a group's room and
  refusal per core, two producer threads against the drain.
- `log_operation_test.cpp` (18 cases): an operation's start, progress and end records and
  what ties them (its id, its parent's, its start's instant), per-core ids, the token's
  ends (its destructor, a move, an assignment over an open one, `cancel`), `release` and
  `resume`, a start the ring drops, the run-time levels (by category, off, all, past the
  slots) and an operation that outlives its category's turning off, a compiled-out
  operation as an empty token, the console's operation lines and their colours, and a
  status: a progress record the console leaves out, and an aside, which it prints only
  when asked for asides; an aside event (`aside_at`) at the instant it was given, after
  the record pushed before it.
- `log_refused.cpp`: `log_refused_1` to `_9`, malformed templates and argument counts, and
  an operation's message of six fields, do not compile (`log_refused_0`, a right one,
  does).
- `log_footprint_probe.cpp`: `log_call_site_footprint`, a compiled-out call, and a
  compiled-out operation's start, progress and end, are no larger than an empty function,
  on every preset.

`mutations.json` lists the mutations each of these kills.
