# skyworks tests

The evidence behind the Verification summary in `../README.md`.

## skyworks_test

`tests/skyworks_test.cpp`, over `serial-bus`'s simulated controller and
`testing::si5340_model`:

- the I2C address;
- `bring_up` in order and on time (nothing before DEVICE_READY, IO_VDD_SEL before any
  other configuration write, the list after 300 ms, soft reset then postamble, locked,
  sticky flags cleared); bursts and page writes counted; never ready (untouched, bounded),
  another part, an old revision's values, never locked (bounded), absent;
- lists that would undo bring-up refused whole; steps out of order refused before the bus;
  the page forgotten after a bus error;
- outputs on and off; status and sticky flags;
- divider reads; a numerator write made active whole; a numerator write cut at every byte
  never made active;
- a DCO offset's frequency and its phase (+1e-7 for 1 s gains one 10 MHz cycle) and the
  numerators made active (nominal, stepped, nominal); negative offsets and the bound; DCO
  refused on a bypassed divider and an integer grade; a failed update's `known()`;
- a chip that lost its power after a DCO step: the next step reports success and changes
  nothing, `read_status` shows it, and bring-up works again.

## Mutations

`tests/mutations.json` (`tools/mutate.py --spec`), each killed by `skyworks_test`.
