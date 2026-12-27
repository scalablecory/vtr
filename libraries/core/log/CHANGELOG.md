# Changelog: log

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Added: waits (decision 0244 amendment A4). `operation::wait<"...">(until, args...)`
  writes what an open operation waits on with a deadline on the logger's clock, carried
  as the time left at the record's instant (`record::wait_left`); `wait<"...">(args...)`
  one whose message names an amount; `waited()` its end. Each is an aside whose site has
  the new `site::wait` (`wait_mark`); the console prints none, a feed prints `= #N text, T
  left` (`, due` once past) and `= #N resumed`. `log_bench` has a case for a wait and its
  end.
  Usage guide unchanged: its examples show operations and their progress; a wait is a
  host's display breadcrumb, which the web host's README shows.

- Added: `logger::aside_at`, an event that is an aside, stamped with the instant given
  rather than now, for a step taken before the logger could record it; and the category
  `cat::boot`, a host's steps from power-on to serving.
  Usage guide unchanged: its examples log as they happen; a record stamped in the past is
  for a host's boot timeline, which the web host's README shows.

- Changed: `queued_sink::write` lets a record go without a slot when its sending sink
  says it prints nothing for it (`prints`, where the sink has one), so a status or an
  aside no longer fills a console's queue and makes it drop lines in a burst.
  `console_sink::prints` and `paced_console::prints` say it: not for a status, nor for an
  aside without `console_options::asides`.
  Usage guide unchanged: what a queued console prints is the same; only the records it
  never printed no longer take its slots.

- Operations (decision 0244): `logger::start` returns an `operation` token
  (`vtr/log/operation.hpp`) whose `progress`, `done`, `failed` and `cancel` write records
  of a new `kind` carrying the operation's id, its parent's and its start's instant; a
  token nothing ended writes `cancelled` when it goes; `release()` and `logger::resume`
  carry one across a seam that cannot hold a token. An operation's message has at most
  five fields. The console writes an operation's mark (`>`, `~`, `<`, `x`), id, an end's
  elapsed time and a start's parent. A start whose level is compiled out returns an empty
  token, which `log_call_site_footprint` holds to an empty function's size.
- Run-time levels: `config::level_slots` above 0 gives each category id below it a minimum
  level that `set_level`, `set_off` and `set_all` change while the program runs, and
  `level_of` reads. With the default (0) nothing changes: no table, no check.
- Known hazards: "A token must not outlive its logger."
- Usage guide updated: operations and run-time levels.
- `operation::status` (decision 0244 amendment A2): a progress record stating the
  operation's state now, its site marked `site::quiet`; the console sink leaves it out.
  `site_of` takes the mark as a fifth parameter (default false).
- Usage guide updated: the watering example's valve states "flowing" with `status`.
- `operation::aside`: a progress record marked `site::aside`, which the console sink
  prints only when `console_options::asides` is set (the web host's live log sets it, so
  `/log` keeps a request's "acked at" and the console leaves it out). `site_of` takes the
  mark as a sixth parameter (default false); a site is never both quiet and an aside.
- Usage guide unchanged: none of its examples has a step for a feed alone.

- `queued_sink` (`vtr/log/queued.hpp`): a sending sink behind a queue of its own, which
  the drain fills at once, so that a slow one (the paced console) falls behind alone. It
  drops what its queue cannot hold, counts it and announces it through itself ("dropped N
  records: this sink fell behind") where the gap is; the other sinks and the logger's ring
  lose nothing to it. The README's hazard on a slow writing sink names it.
  Usage guide unchanged: its examples have no sink slower than their records.

- A call with an integer of more than 64 bits does not compile. With the compiler's
  extensions on (`-std=gnu++23`, CMake's default) `__int128` was taken as an integer and
  its low 64 bits were logged.
  Usage guide unchanged: it passes no such integer.
- A usage guide (`USAGE.md`) and six examples whose output is tested. The per-test list
  moved from the README to `tests/README.md`.
- Known hazards, now in the README; the code is as it was:
  "Only core 0 may drain.", "`core()` is trusted." and "A sending sink has no flush."

- `logger::room()` and `logger::refuse(count)`: a group of records logged as one entry
  (an mDNS address set a line per address) is logged whole or refused whole, its records
  counted as drops. `ring::drop` takes a count and `ring::room()` says how many records
  `reserve` would take.

- `text_target` (`vtr/log/text.hpp`): an output chosen at run time, an object and its
  write function. `paced_console` takes an output parameter `Out` (its window, as before,
  by default; or `text_target`), so a program whose other console sink formats through a
  `text_target` holds one instantiation of `console_sink` and the message formatter
  instead of two.

- `paced_console` sends a line that a synchronous write ended (a host's print during the
  line's send) again from its start after the write, up to `line_restarts` times, instead
  of cutting it: the line is on the console whole, after a fragment of it. Before, the
  rest was cut, so a host print at the moment of an event (the certificate reissued for a
  new address) could drop that event's log line. Hazard: "The paced console's lines and a
  synchronous write on the same UART" (the fragment).

- A line shows the time as it was when its record was logged: `set_utc_offset`,
  `set_approximate_utc_offset` and `clear_utc_offset` take the logger clock's instant of
  the change (`console_sink`, `paced_console`), and a record logged before it prints with
  the offset before (`line_clock`, one change back). Before, a record that waited in the
  rings or a paced send took the offset in force when it was printed, so an RTC-stamped
  line could print as NTP's and two sinks could print one record differently.

- `paced_console<Port, Sched, Marks>` (`vtr/log/paced.hpp`): the console sink's lines on a
  UART as a sending sink that writes what the transmit FIFO takes and suspends a FIFO
  drain time while it is full; a line the port does not take for `stall_drains` drain
  times, or that a synchronous write ends, is cut, counted (`cut_lines`) and noted before
  the next line.

- `console_sink<Out, Marks>`: with `Marks`, `set_approximate_utc_offset` stamps lines
  `~HH:MM:SS.cc` (`write_approximate_timestamp`), a real-time clock's time before NTP's
  (decision 0108 amendment A4); without it the sink is unchanged.

- A real field prints as the shortest text that reads back to the same double
  (`charconv::format_double`, as `std::to_chars` writes it), replacing six significant
  digits scaled by repeated division in double. `log` depends on `charconv`.
- `write_unsigned` (and so every integer field) writes with `charconv::format_integer`.
- Escaping writes a backslash as `\x5c`, so it is reversible. Drops with no record after
  them are reported once the drain finds every ring empty: a record carries its ring's
  drop total (`record::drops`, replacing `dropped_before`), and the ring counts what the
  drain reported (`unreported_before`, `unreported`, `reported`; `pending_drops` is gone).
- Experimental: records with typed fields and compile-time message templates, per-core
  rings with counted and reported drops, `noexcept` logging, compile-time filtering by
  level, category and sink (gated by `log_call_site_footprint`), static fan-out, the
  drain task with writing and sending sinks, the console sink and the recording sink
  (decision 0108 items 20 to 23). `write_timestamp` and `category_columns` public, so
  text-grid's display sink draws the console's line.
