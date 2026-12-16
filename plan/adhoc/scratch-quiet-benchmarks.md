# Scratch: the quiet-machine benchmark backlog (work in progress, removed before the report)

Measured in one quiet window, under `tools/perf/lock.py`, 75 minutes in all, in order:

- [ ] 12g: `web_json_bench`, `log_bench` and `log_linux_bench`, `text_grid_bench` (and
      its longest pass per size), `throw_trace_bench` (capture and none), `http2_bench`
      before and after.
- [ ] 12d: `charconv_bench` (absolute, and the read-twice cases), `web_bench` wall time.
- [ ] io-prototype: `parse_bench` wall time, on the `io-prototype-measure` branch.
- [ ] 13, 13d, 13e, 13k as time allows.
