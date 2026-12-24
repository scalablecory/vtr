# sciosense tests

The evidence behind the Verification summary in `../README.md`.

## sciosense_test

`tests/sciosense_test.cpp`, over `serial-bus`'s simulated controller and
`testing::as6500_model`:

- the configuration image byte by byte, and its refusals;
- `start`'s sequence and its tPOR waits (no access within tPOR); an absent converter, MISO
  stuck low and no device (`wrong_id`, measurement not started); configuration writes lost
  (`verify_failed`, no init); a bus error at each step;
- `read_channel`, empty and out-of-range results;
- `drain`: its order across channels, an empty drain, a full FIFO (flagged; the dropped
  stops and the two restart stops gone), 4x resolution's depth, a converter that never
  empties (bounded, `pending`), out-of-range results counted, a bus error mid-drain (the
  earlier rounds delivered, the burst's results lost);
- decoding agrees with `gpsdo::decode_result`; two converters on one bus.

## Mutations

`tests/mutations.json` (`tools/mutate.py --spec`), each killed by `sciosense_test`.
