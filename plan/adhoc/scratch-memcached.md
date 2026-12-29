# Scratch: memcached's fill by token

Removed before the report. The proposal itself is decision 0288.

- `get` gives a `found`: a value, or the right to fill (key, token, number of the connection).
  `cache.fill(found, value, keep_for)`; no plain `set`. `remove` as before; `remove_surely` throws.
- A place is kept 10 s by the server (`mg K k v c N10`). Whoever meets it meanwhile (`Z`) reads
  the database and fills nothing.
- `within` 100 ms. A line whose first answer is late and that heard nothing for `within` is quiet:
  calls are a miss at once. It is closed `within` + 1 s after its first unanswered question;
  opening may take 5 s, for which nobody waits longer than `within`.
- A fill is not queued behind a write that is under way for a quarter of `within`.
- No rest only after a line that answered a call, not `mn` alone.
- Order of work: wire, line and keeper, made-up server, tests, all orders, the real server,
  documents, mutations.
