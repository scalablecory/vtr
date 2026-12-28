# log

Status: experimental (0.1.0). Decision 0108 (items 20 to 23); operations and run-time
levels, decision 0244.

Names: target `vtr::log`, include `<vtr/log/...>`, namespace `vtr::log`.

An event log for code with no OS and no heap: a call site puts a fixed-size record (its
instant, level, category, message template and typed field values) in its core's ring
and returns; a drain task writes the records to the sinks, which do the formatting. It
is standalone and freestanding (it needs `core`, `time`, `coro`, `async-io` and
`charconv`, not the executor). It is not a printf: a structured sink gets each field's
name, type and value. [USAGE.md](USAGE.md) shows it in use.

- Records: a monotonic instant, five levels, a category (`dhcp`, `dns`, `ntp`, `http`,
  `tls`, `mdns`, `net`, `app`, `log`, or the application's own), a message template
  checked at compile time (`"lease {addr} for {lease_s}s"`: one argument per
  placeholder), up to six fields (signed, unsigned, real, bool, duration, IPv4, IPv6,
  text) and 64 bytes for the texts they copy, truncated at a UTF-8 boundary and flagged.
- Logging never blocks, never fails and never throws: a full ring drops the record, counts
  it, and the drain writes "dropped N records on core C" where the gap is (before the
  core's next record, or, when none follows, once it finds every ring empty).
- Groups: a caller that logs several records as one entry (a list a line each) asks
  `room()` first and refuses the group with `refuse(count)` when its ring cannot take it
  whole, so the entry is logged whole or not at all, its records counted as drops.
- Operations (decision 0244): `start` returns a move-only token for something that takes
  time (a request, a lookup, a handshake); its `progress`, `done`, `failed` and
  `cancelled` records carry its id, its parent's and its start's instant, so a sink draws
  a line that evolves, with its elapsed time and the operations under it. A token nothing
  ended writes `cancelled` when it goes. Ids are per core, never 0. Its `status` is a
  progress record stating its state now (decision 0244 A2), which the console leaves out;
  its `aside` a progress record the console prints only with `console_options::asides`
  (a feed's), for a step too frequent for the console's reader. The logger's `aside_at`
  makes an event that is an aside, stamped with the instant it is given: a step taken
  before the logger could record it (a host's boot steps, category `boot`). Its `wait` is
  an aside marked `site::wait` naming what it waits on now (decision 0244 A4), with a
  deadline (the record carries the time left at its instant, `record::wait_left`) or an
  amount its message names, and `waited` its end: a sink that draws the line counts
  down at each paint; the console prints neither, a feed prints `= #41 ..., 1.8 s left`.
- Compile-time filtering: a level below `min_level`, a category `enabled<C>` refuses, or
  a logger with no sink costs no code at the call site (a footprint gate proves it); an
  operation whose start is compiled out is an empty token that writes nothing.
- Run-time levels (`config::level_slots` above 0): a minimum level per category, changed
  while the program runs (`set_level`, `set_off`, `set_all`); an operation started while
  its category was on writes its progress and end after it goes off. With no slots the
  logger has no table and no check.
- Static fan-out: `log::sinks<A, B, ...>` writes each record to every sink in order.
- Sinks: writing sinks (`write(const record&) noexcept`) and sending sinks (`send`
  returning `task<void>`, for the remote exporters to come); the console sink, the
  recording sink; the display's lives in `text-grid`.
- The console sink: one line per record, uptime or UTC time (with `Marks`, an approximate
  UTC too, `~HH:MM:SS.cc`, a real-time clock's before NTP's), an operation's mark and id
  (`> #12` a start, `~` a progress, `<` a done or cancelled end, `x` a failed one) with an
  end's elapsed time and a start's parent, ANSI colours on request,
  field texts escaped (a backslash too, so the escaping is reversible) so a peer cannot
  drive the terminal or forge an escape.
- The paced console: the console sink's lines on a UART, sent as a sending sink that
  writes what the transmit FIFO takes and suspends while it is full, so a line at a real
  baud rate never holds the drain's core; a stuck UART cuts the line, counted and noted.
- The queued sink: a sending sink behind a queue of its own, which the drain fills at
  once, so a slow sink (the paced console) falls behind alone and counts and announces its
  own drops, while the other sinks and the logger's ring lose nothing to it.
- Multicore: one SPSC ring per core, merged by the drain by instant, ties by core.

API: `vtr/log/logger.hpp` (`logger`, `config`, `valid`, `logger_stats`),
`vtr/log/operation.hpp` (`operation`, `op_id`, `op_parts`), `vtr/log/record.hpp`
(`record`, `kind`, `level`, `category`, `cat::`), `vtr/log/sink.hpp`
(`sink`, `writing_sink`, `sending_sink`, `sinks`), `vtr/log/drain.hpp` (`drain`),
`vtr/log/console.hpp` (`console_sink`), `vtr/log/paced.hpp` (`paced_console`,
`paced_port`), `vtr/log/queued.hpp` (`queued_sink`), `vtr/log/recording.hpp`
(`recording_sink`),
`vtr/log/text.hpp` (`write_message`, `format_message`, `text_target`). Two sinks of one
program that both format through a `text_target` (`console_sink<log::text_target>`,
`paced_console<..., log::text_target>`) share one copy of the formatter, at an indirect
call per `console_chunk` bytes.

```cpp
using console = log::console_sink<x86_64::serial_console>;
log::logger<log::config, log::sinks<console>> lg(time::clock_ref(clock),
    log::sinks<console>(console({}, {.colors = true, .uptime_origin = clock.now()})));
ex.spawn(log::drain(lg, ex, stop.token()), "log");
lg.info<log::cat::dhcp, "lease {addr} for {lease_s}s">(lease.address, lease.seconds);
lg.warning<log::cat::tls, "handshake failed: alert {alert}">(alert);
auto lookup = lg.start<log::cat::dns, "lookup {name}">(name);  // "> #7 lookup ..."
lookup.done<"{addr}">(found);                                  // "< #7 (14 ms) ..."
```

Examples: `examples/log_example.cpp` (three lines), `examples/log_greenhouse.cpp`
(categories, settings and the drain task), `examples/log_gardener.cpp` (a sink of your
own), `examples/log_visitors.cpp` (hostile text and a burst larger than the ring),
`examples/log_threads.cpp` (several threads), `examples/log_greenhouse_test.cpp` (a
test with a recording) and `examples/log_watering.cpp` (operations under another, and a
level changed while it runs). On Linux, stderr with colours on a terminal is
`hal/linux/log-linux`.

Untrusted input: texts a peer sends, escaped for a console; fuzzed by `log_text_fuzz`.
Footprint gate: `log_footprint`.

## Files
- `include/vtr/log/log.hpp`: includes the logger, the text formatting and the console.
- `include/vtr/log/record.hpp`: `level`, `category` and the `cat::` categories, `kind`
  (an event or an operation's start, progress or end), the field types, `site`,
  `operation_link`, `record` (192 bytes) and `field_view`.
- `include/vtr/log/operation.hpp`: `op_id`, `op_parts`, and `operation`, the token a
  `start` returns (empty when its start is compiled out).
- `include/vtr/log/message.hpp`: `message_text`, the template grammar and its parser,
  `site_of`, the field types a call accepts and how each is stored.
- `include/vtr/log/ring.hpp`: the per-core ring, single-core (plain indices) or SPSC.
- `include/vtr/log/sink.hpp`: the sink concepts and `sinks<...>`.
- `include/vtr/log/logger.hpp`: `config`, `valid`, `logger_stats`, `logger` and its
  contracts (the run-time levels and an operation's start and resume among them);
  `detail/logger_impl.hpp`: the push, the operation ids and the drain's merge.
- `include/vtr/log/drain.hpp`: the drain task and `drain_scheduler`.
- `include/vtr/log/text.hpp`: the formatting of fields and messages, `buffer_out`,
  `text_target` (an output chosen at run time);
  `detail/text_impl.hpp`: the bodies (UTF-8 checks, reals, durations).
- `include/vtr/log/console.hpp`: `console_options`, `console_sink`, and the line's parts
  another sink draws the same way (text-grid's `log_sink`): `write_timestamp`,
  `write_approximate_timestamp`, `approximate_flag`, `line_clock` (the offset in force
  when a record was logged), `category_columns`, `operation_marker`, `kind_color`,
  `write_elapsed`.
- `include/vtr/log/paced.hpp`: `paced_port`, `paced_console` (a UART's console as a
  sending sink), `stall_drains`, `line_restarts`.
- `include/vtr/log/queued.hpp`: `queued_sink` (a sending sink behind its own queue, a
  writing sink to the drain), `queued_drop_site`, `queued_failure_pause`.
- `include/vtr/log/recording.hpp`: `recording_sink<N>`.
- `examples/greenhouse.hpp`: what four of the examples share.

## Ownership, cancellation, allocation
Nothing allocates. A logger holds its sinks (by value, or by reference when the
`sinks<>` element is a reference), `cores` rings of `ring_records` records, and one
record for the drop warning: about 12.5 KiB per core at the defaults. A record owns
copies of its texts; its site is static. The ring slot a record occupies is the
producer's until committed, the drain's until consumed; a sending sink's `send` reads
the record until its task completes. The drain is one coroutine frame (plus each sending
sink's own per send); on `stop` it returns at its next suspension, a waiting send gets
the same token, and records left in the rings stay there for `drain_some`.

A `queued_sink` copies each record into slots its owner gives (and keeps alive), so the
ring slot goes back as soon as the writing sinks have it; its task (`run`) is one frame,
plus the sending sink's own per send. A full queue drops the record for that sink alone,
counted (`dropped`) and announced through it before the first record queued after the
gap ("dropped N records: this sink fell behind"), or once the queue is empty. A send that
throws a `vtr::failure` is counted (`failures`) and paused after
(`queued_failure_pause`), as the drain does.

The drain sleeps when every ring is empty. A record committed on core 0 wakes it by
requesting cancellation of the source it sleeps on; that source is registered only for
the wait, and unregistered however the wait ends.

### Errors
- A logging call is `noexcept` and has no outcome: a full ring is a counted drop
  (`logger_stats::dropped`), reported in the log (decision 0096: a log failure is not the
  caller's failure).
- `drain_some`, `next`, `consume` and the writing sinks are `noexcept`.
- `drain` catches a `vtr::failure` thrown by a sending sink's `send`, counts it
  (`sink_failures`), pauses `failure_pause`, and goes on; that record is lost for that
  sink only. Anything else a `send` throws leaves the drain task (a detached task's
  hook, or a panic). This catch is the library's one conversion boundary.
- A malformed template or a wrong argument count is a compile error, not a run-time one.

## Limits and frames
- `max_fields` (6) fields per record, five for an operation's (its link takes the last
  slot); `text_capacity` (64) bytes of text per record, shared by its text fields in
  order; a template up to 65535 bytes, names up to 255.
- `level_slots` (0 by default) run-time levels, a byte each, for the categories with ids
  below it; a category past them is refused at compile time.
- An operation's token: a logger pointer, its start's instant and two ids (24 bytes at
  most on both pointer widths); none when its start is compiled out.
- `ring_records` (64) records per core, a power of two; `cores` up to 255.
- `drain_batch` (8) records per drain resumption before it yields.
- `console_chunk` (128) bytes per console write; a longer line is several writes.
- A record stamps its ring's drop total modulo 2^32: a gap of 2^31 drops or more between
  two reports is reported short (the total, `dropped`, is 64-bit and exact).
- `stall_drains` (4): the paced console cuts a line when its port takes no byte for that
  many FIFO drain times in a row (`fifo_drain`, the time a full FIFO takes to empty at the
  port's baud rate: 1.39 ms for 16 bytes at 115,200). A UART that sends at its rate takes
  a byte every drain time, so four is one that is stuck (absent, gated, or held by flow
  control), not a slow one; the line costs the drain at most that long, not the core.
- `line_restarts` (2): the paced console sends a line that synchronous writes ended again
  from its start at most that many times, then cuts it: a host's prints for one event end
  it once or twice, and prints that keep coming are not chased.
- The paced console renders a line `console_chunk` bytes at a time into a window of its
  own, once per chunk: no line is too long for it.
- Frames: `drain` is one frame for the logger's life; a sending sink adds `deliver_all`'s
  frame and its own per record (the paced console's holds no buffer).

## Known hazards
- Multicore: the drain merges what is already published. A record another core publishes
  after a later one was written is written when found, out of instant order; each core's
  own order is always kept. Records on cores other than 0 do not wake the drain: it looks
  every `remote_poll`.
- **Only core 0 may drain.** A record of core 0 wakes the drain's task directly, through
  a plain pointer, so `core()` must be 0 where `drain` runs. Nothing checks it.
- **`core()` is trusted.** A number not below `cores` is an access past the rings, and two
  threads with one number corrupt their ring, both unchecked.
- **A sending sink has no flush.** `drain_some` does not compile with one, and `drain`
  returns with records still in the rings when it is stopped.
- Arguments of a compiled-out call are still evaluated (as any function's): pass values,
  not computations.
- **A token must not outlive its logger.** An operation holds a plain pointer to the
  logger that started it, and its destructor writes `cancelled` through it. A part that
  keeps an operation past the logger's life releases it (`release()`, no record) first.
- An end the ring drops leaves its start open for a reader: a sink cannot tell it from a
  long operation until the drop report that follows (its id is not in it).
- A writing sink runs on the drain's core for each record it writes, so a slow sink holds
  that core. A sink whose device takes time (a UART at a real baud rate: a 100-byte line
  is about 9 ms at 115,200) holds it that long per line, and `drain_batch` lines before
  the drain yields: such a device belongs behind a sending sink that suspends while it is
  busy, as `paced_console` does for a UART. A sending sink the drain awaits still holds
  the ring's records while it sends: under a burst the ring fills and every sink loses
  records. A slow one goes behind a `queued_sink`, which falls behind alone.
- The paced console's lines and a synchronous write on the same UART (a start-up print, a
  host's print when an address changes, a panic) share it: the port ends the paced line
  with a newline before the write, so the part already sent stays on the console as a
  fragment, and the line goes out again whole after the write (up to `line_restarts`
  times; then it is cut). A reader of the console sees the fragment as a line of its own
  that the whole line follows. The paced console takes `fifo_drain` from the port, not
  from the UART's real rate: at a faster rate it asks again late, at a slower one early.

## Not supported
- Logging from an interrupt handler: the ring has one producer per core, task context.
  Nothing checks it; a handler that logs can corrupt the slot a task is filling.
- More than six fields or a field type outside the list: a compile error.
- Remote sinks (syslog, OTLP, Application Insights) and a file sink: the concept admits
  them (`sending_sink`), none is in this library.
- Changing which categories are compiled in at run time: a run-time level only raises a
  category's threshold above `min_level`, or turns it off and on.
- An ambient current operation (a parent found without being passed): parents are passed
  explicitly (decision 0244 item 12).

## Verification

- `log_test`: records, filtering, the ring's bounds and its drop reports, fan-out.
- `log_text_test`: how values and lines are written, and the escaping, which is also
  fuzzed.
- `log_drain_test` and `log_paced_test`: the task that writes, sinks that wait or fail,
  and the console on a model of a UART.
- `log_queued_test`: a slow sink awaited by the drain makes the ring drop records for the
  sink beside it; behind its queue only it drops, and its notice goes where the gap is; a
  send that throws is counted and paused after; a record the sink prints nothing for
  takes no slot (and with a sink that cannot say so, the same burst drops).
- `log_cores_test`: several cores, two real threads among them.
- `log_gnu_test` and a case of `log_test`: with the compiler's extensions on and off,
  `__int128` is refused.
- `log_operation_test`: an operation's records and what ties them, its token's ends, a
  drop while it is open, the run-time levels, and the console's operation lines.
- `log_wait_test`: a wait's deadline as the time left, an amount, a past deadline, its
  end, the feed's lines and none on the console, and nothing from a closed, off or
  compiled-out token.
- `log_refused_0` to `_9`: a malformed message, and an operation's message of six fields,
  do not compile.
- `log_call_site_footprint`: a compiled-out call, and a compiled-out operation's start,
  progress and end, are no larger than an empty function.
- The examples' output, compared line for line.

[tests/README.md](tests/README.md) says what each covers; the mutations are in
`tests/mutations.json`.

## Benchmarks
`log_bench`, 2026-12-24, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned),
linux-clang (clang 20.1.2, optimized), under the measurement lock at a 1-minute load of
0.96 to 0.99, `tools/bench/collect.py --runs 5 log_bench`, fastest median of five:

| Benchmark | ns/op |
|---|---|
| an enabled call (clock, two fields into the ring), drained to a null sink | 5.9 |
| the same call with its level compiled out | 0.3 |
| a call and its console line (fields formatted, a request path escaped) | 279.3 |
| the same console line into an out-of-line output | 338.8 |
| the same console line through a `text_target` | 334.8 |
| an operation (start with a field, done with a field), drained to a null sink | 12.6 |
| the same operation with its category off at run time | 0.4 |
| the same operation with its level compiled out | 0.3 |
| an enabled call through a logger with run-time levels, drained to a null sink | 7.3 |
| the same call with its category off at run time | 0.4 |

An operation is two records, so about twice an event; a run-time level costs an enabled
call 1.4 ns (a load and a compare) and turns an off one into 0.4 ns.

Instructions per operation (`tools/perf/insn.py`, linux-clang, 2026-12-18; a count, not a
time): a call and its console line 3,024.4; the same line into an output called out of
line (the paced console's window) 3,548.5; through a `text_target` over that output
3,550.5.
